#!/usr/bin/env python3
"""nxab: in-boot ABBA A/B against the Switch NRO/NSP debug server (NWIIU_NX_ABSRV=1, nx/ab_proto.h).

  python3 -I nxab.py <switch-ip> --a NWIIU_NX_CORE3=off --b NWIIU_NX_CORE3=cafe2 [--secs 30] [--reps 2] [--settle 2]
                     [--metric wall_ms_f] [--port 28780] [--out ./nxdbg-out]

Order per rep: A B B A (ABBA). Each arm: SET its words, ARM <name>, drop the first --settle seconds (and every window
flagged settle=1), then collect --secs of W lines. Per arm: mean +- 95 % CI (Student t over BLOCK means = one value
per arm visit, so slow drift and window autocorrelation do not shrink the interval), plus the window-level figure for
reference. Delta B - A with a 95 % CI (Welch over block means). Logs: <out>/nxab-<stamp>.log (every line both ways)
and .tsv (one row per window). Only LIVE words may be used (NWIIU_NX_CORE3 audio/helper/cafe2/off, NWIIU_NX_GUEST_PRIO);
the server refuses others. Stdlib only."""
import argparse
import math
import os
import socket
import sys
import time

# two-sided 95 % Student t quantiles, df 1..30 (df > 30 -> 1.96)
_T95 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145, 2.131,
        2.120, 2.110, 2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064, 2.060, 2.056, 2.052, 2.048, 2.045, 2.042]


def t95(df):
    if df < 1:
        return float("nan")
    return _T95[df - 1] if df <= 30 else 1.96


def parse_w(line):
    """'W seq=1 arm=A settle=0 ms=500.0 ...' -> dict (numbers as float, arm as str); None if not a W line."""
    if not line.startswith("W "):
        return None
    out = {}
    for tok in line[2:].split():
        if "=" not in tok:
            continue
        k, v = tok.split("=", 1)
        if k == "arm":
            out[k] = v
            continue
        try:
            out[k] = float(v)
        except ValueError:
            out[k] = v
    return out


def mean_ci(xs):
    """(mean, half-width of the 95 % CI, n). half-width nan for n < 2."""
    n = len(xs)
    if n == 0:
        return float("nan"), float("nan"), 0
    m = sum(xs) / n
    if n < 2:
        return m, float("nan"), n
    var = sum((x - m) ** 2 for x in xs) / (n - 1)
    return m, t95(n - 1) * math.sqrt(var / n), n


def welch_delta(a, b):
    """B - A: (delta, 95 % half-width, df) from two samples (block means)."""
    na, nb = len(a), len(b)
    if na < 2 or nb < 2:
        return (sum(b) / nb - sum(a) / na if na and nb else float("nan")), float("nan"), 0
    ma, mb = sum(a) / na, sum(b) / nb
    va = sum((x - ma) ** 2 for x in a) / (na - 1)
    vb = sum((x - mb) ** 2 for x in b) / (nb - 1)
    se2 = va / na + vb / nb
    if se2 == 0:
        return mb - ma, 0.0, na + nb - 2
    df = se2 ** 2 / ((va / na) ** 2 / (na - 1) + (vb / nb) ** 2 / (nb - 1))
    return mb - ma, t95(int(df)) * math.sqrt(se2), df


def abba(reps):
    return ["A", "B", "B", "A"] * reps


def parse_words(items):
    out = []
    for it in items or []:
        if "=" not in it:
            raise SystemExit(f"nxab: word '{it}' needs WORD=value")
        k, v = it.split("=", 1)
        out.append((k, v))
    return out


def block_means(windows, metric):
    """windows: list of (visit index, arm, dict). -> {arm: [mean of metric per visit]} (windows with metric < 0 skipped)."""
    acc = {}
    for visit, arm, w in windows:
        v = w.get(metric)
        if not isinstance(v, float) or v < 0 or w.get("frames", 0) <= 0:
            continue
        acc.setdefault((visit, arm), []).append(v)
    out = {}
    for (visit, arm), xs in sorted(acc.items()):
        out.setdefault(arm, []).append(sum(xs) / len(xs))
    return out


def summarize(windows, metric):
    lines = []
    blocks = block_means(windows, metric)
    for arm in ("A", "B"):
        flat = [w[metric] for _, a, w in windows if a == arm and isinstance(w.get(metric), float) and w[metric] >= 0]
        m, h, n = mean_ci(blocks.get(arm, []))
        fm, fh, fn = mean_ci(flat)
        lines.append(f"{arm}: {metric} {m:.3f} +- {h:.3f} (95 %, {n} blocks)   windows: {fm:.3f} +- {fh:.3f} (n={fn})")
    d, h, df = welch_delta(blocks.get("A", []), blocks.get("B", []))
    base = mean_ci(blocks.get("A", []))[0]
    pct = 100.0 * d / base if base and not math.isnan(base) else float("nan")
    verdict = "NOISE" if math.isnan(h) or abs(d) <= h else ("B LOWER" if d < 0 else "B HIGHER")
    lines.append(f"delta B-A: {d:+.3f} +- {h:.3f} ({pct:+.1f} %, df {df:.1f}) -> {verdict}")
    return lines


class Conn:
    def __init__(self, host, port, log):
        self.s = socket.create_connection((host, port), timeout=10)
        self.buf = b""
        self.log = log

    def send(self, line):
        self.log(">> " + line)
        self.s.sendall((line + "\n").encode())

    def lines(self, timeout):
        self.s.settimeout(timeout)
        try:
            data = self.s.recv(65536)
        except socket.timeout:
            return []
        if not data:
            raise ConnectionError("server closed")
        self.buf += data
        out = []
        while b"\n" in self.buf:
            l, self.buf = self.buf.split(b"\n", 1)
            s = l.decode(errors="replace").rstrip("\r")
            self.log("<< " + s)
            out.append(s)
        return out

    def expect(self, prefix, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            for l in self.lines(1):
                if l.startswith(prefix) or l.startswith("ERR"):
                    return l
        raise TimeoutError(f"no {prefix} reply")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("host")
    ap.add_argument("--port", type=int, default=28780)
    ap.add_argument("--a", action="append", default=[], help="WORD=value for arm A (repeatable)")
    ap.add_argument("--b", action="append", default=[], help="WORD=value for arm B (repeatable)")
    ap.add_argument("--secs", type=float, default=30)
    ap.add_argument("--settle", type=float, default=2)
    ap.add_argument("--reps", type=int, default=2)
    ap.add_argument("--metric", default="wall_ms_f")
    ap.add_argument("--out", default=os.path.join(os.getcwd(), "nxdbg-out"))
    a = ap.parse_args(argv)
    arms = {"A": parse_words(a.a), "B": parse_words(a.b)}
    os.makedirs(a.out, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    logp = os.path.join(a.out, f"nxab-{stamp}.log")
    tsvp = os.path.join(a.out, f"nxab-{stamp}.tsv")
    logf = open(logp, "w")

    def log(s):
        logf.write(f"{time.time():.3f} {s}\n")
        logf.flush()

    c = Conn(a.host, a.port, log)
    c.send("HELLO")
    hello = c.expect("HELLO")
    print(hello)
    windows = []
    keys = ["seq", "ms", "frames", "wall_ms_f", "main_ms_f", "render_ms_f", "cafe0_ms_f", "draws_f", "pi_mean", "pi_p95", "pi_max", "pi_n"]
    with open(tsvp, "w") as tsv:
        tsv.write("visit\tarm\t" + "\t".join(keys) + "\n")
        for visit, arm in enumerate(abba(a.reps)):
            for k, v in arms[arm]:
                c.send(f"SET {k} {v}")
                r = c.expect("OK SET")
                if r.startswith("ERR"):
                    print("nxab: refused:", r)
                    c.send("QUIT")
                    return 2
            name = f"{arm}{visit}"
            c.send(f"ARM {name}")
            c.expect("OK ARM")
            t_start = time.time()
            t_end = t_start + a.settle + a.secs
            got = 0
            while time.time() < t_end:
                for l in c.lines(1):
                    w = parse_w(l)
                    if not w or w.get("arm") != name or w.get("settle", 0) >= 1 or time.time() < t_start + a.settle:
                        continue
                    windows.append((visit, arm, w))
                    tsv.write(f"{visit}\t{arm}\t" + "\t".join(str(w.get(k, "")) for k in keys) + "\n")
                    got += 1
            tsv.flush()
            print(f"visit {visit} arm {arm}: {got} windows")
    c.send("QUIT")
    for l in [hello, f"metric={a.metric} order=ABBAx{a.reps} secs={a.secs} settle={a.settle} A={a.a} B={a.b}"] + \
            summarize(windows, a.metric) + summarize(windows, "pi_p95"):
        print(l)
        log("== " + l)
    print(f"logs: {logp} {tsvp}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
