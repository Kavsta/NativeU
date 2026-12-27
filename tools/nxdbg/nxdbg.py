#!/usr/bin/env python3
"""nxdbg: Wi-Fi live debug client for the Switch runtime's NWIIU_NX_NETDBG=1 server (platform/switch nx/netdbg.h).

  python3 -I nxdbg.py <switch-ip> log   [--stats-ms 1000] [--no-w] [--out ./nxdbg-out]
  python3 -I nxdbg.py <switch-ip> watch <hex addr> <u8|u16|u32|f32|f64> [hz] [<addr> <type> [hz] ...] [--log]
  python3 -I nxdbg.py <switch-ip> peek  <hex addr> [len]
  common: --port 28780  --once (no auto-reconnect)  --secs N (stop after N s)

Live tools (same server; one connection, request/response; files go to --out, default ./nxdbg-out):
  nxdbg.py <ip> list [live|boot|all]           live words (LW) and boot-only words (LB)
  nxdbg.py <ip> get <WORD>  |  set <WORD> <value> [<WORD> <value> ...]   (applied at the owner's next frame boundary)
  nxdbg.py <ip> shot [--factor 1|2|4]          presented picture -> shot-<stamp>.png (<= 1 per second)
  nxdbg.py <ip> draws                          next frame's draw list -> draws-<stamp>.txt + unique shader keys
  nxdbg.py <ip> shader override <key> default|plain|base|off | shader revert <key> | shader clear | shader list
  nxdbg.py <ip> inject <hex16.frag|hex16.vert> <file.dksh|file.glsl>   live DKSH swap (revert: shader revert <key>)
  nxdbg.py <ip> bisect [--mode-override plain|base|off] [--stage frag|vert|both] [--keys FILE]
                       [--sat X,Y,W,H MIN | --ref good.png --region X,Y,W,H --thresh 12]   (default: asks y/n)
  nxdbg.py <ip> compare <key> [<key> ...] [--a default] [--b plain|base|off|inject:FILE] [--shots 3]
         per key: N shots per arm, A-A / B-B noise floors and A-B diff (max, mean, % px > 8, PSNR) + heatmap png
  A/B timing of any live word: nxab.py <ip> --a WORD=v --b WORD=v (nxab's SET goes through the same registry).

log:   tails every runtime log line (the same text as the run log on the SD card), the S stats lines (swaps, frames,
       wall/main ms per frame, draws per frame, ring use, drops) and D drop notices; everything is also saved to
       <out>/netdbg-<stamp>.log. W lines (nxab windows) are saved but only printed with --w.
watch: V lines (one per sample, host value of big-endian guest memory). peek: one P line (hex bytes, guest order).
The client only connects to the console (LAN); the console refuses non-LAN peers and refuses to start at all unless
its Nintendo-host DNS block is active. Reconnects every 2 s when the link drops (the game keeps running). Stdlib only.
"""
import argparse
import os
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # python3 -I drops the script dir
import nxlivelib as lv  # noqa: E402

PORT = 28780
TYPES = ("u8", "u16", "u32", "f32", "f64")
HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.join(os.getcwd(), "nxdbg-out")


def parse_addr(s):
    v = int(s, 16)
    if not 0 <= v <= 0xFFFFFFFF:
        raise ValueError("address out of 32-bit range: %s" % s)
    return v


def watch_specs(items):
    """['10001000','f32','30','10002000','u32'] -> [(0x10001000,'f32',30), (0x10002000,'u32',10)]"""
    out, i = [], 0
    while i < len(items):
        if i + 1 >= len(items):
            raise ValueError("watch needs <addr> <type> [hz]")
        addr, typ = parse_addr(items[i]), items[i + 1]
        if typ not in TYPES:
            raise ValueError("type must be one of %s" % "|".join(TYPES))
        hz = 10
        i += 2
        if i < len(items) and items[i].isdigit():
            hz = int(items[i])
            i += 1
        if not 1 <= hz <= 60:
            raise ValueError("hz must be 1..60")
        out.append((addr, typ, hz))
    return out


def commands(mode, args):
    """Lines the client sends after HELLO for a mode."""
    if mode == "log":
        return ["STATS %d" % args.stats_ms, "LOG on"]
    if mode == "peek":
        return ["PEEK %08x %d" % (parse_addr(args.rest[0]), int(args.rest[1]) if len(args.rest) > 1 else 16)]
    if mode == "watch":
        cmds = ["WATCH %08x %s %d" % w for w in watch_specs(args.rest)]
        if args.log:
            cmds += ["STATS %d" % args.stats_ms, "LOG on"]
        return cmds
    raise ValueError(mode)


def show(line, mode, args):
    """What to print for one server line (None = save only)."""
    if line.startswith("W "):
        return line if args.w else None
    if line.startswith("L "):
        return line[2:] if (mode == "log" or args.log) else None
    return line


class Conn:
    def __init__(self, host, port, timeout=5.0):
        self.s = socket.create_connection((host, port), timeout=timeout)
        self.s.settimeout(0.5)
        self.buf = b""

    def send(self, line):
        self.s.sendall((line + "\n").encode("ascii"))

    def lines(self):
        """Yields complete lines; yields None on a read timeout; raises ConnectionError on EOF."""
        while True:
            try:
                d = self.s.recv(65536)
            except socket.timeout:
                yield None
                continue
            if not d:
                raise ConnectionError("server closed")
            self.buf += d
            while b"\n" in self.buf:
                ln, self.buf = self.buf.split(b"\n", 1)
                yield ln.decode("utf-8", "replace").rstrip("\r")

    def close(self):
        try:
            self.send("QUIT")
        except OSError:
            pass
        self.s.close()


LIVE_MODES = ("list", "get", "set", "shot", "draws", "shader", "inject", "bisect", "compare")


def stamp():
    return time.strftime("%Y%m%d-%H%M%S")


def save_bytes(outdir, name, data):
    os.makedirs(outdir, exist_ok=True)
    p = os.path.join(outdir, name)
    with open(p, "wb") as f:
        f.write(data)
    return p


def parse_region(s):
    v = [int(x) for x in s.split(",")]
    if len(v) != 4:
        raise ValueError("region = X,Y,W,H")
    return tuple(v)


def get_draws(c):
    r, body, _ = c.cmd("DRAWS dump")
    return r, [d for d in (lv.parse_draw(l) for l in body) if d]


def oracle(c, args, out, ask=input):
    """-> fixed(subset) for bisect: applies overrides, takes a shot, judges it."""
    ref = None
    if args.ref:
        with open(args.ref, "rb") as f:
            ref = lv.decode_image(f.read())
    state = {"set": set(), "n": 0}

    def apply(subset):
        want = set(subset)
        for k in sorted(state["set"] - want):
            c.cmd("SHADER revert %s" % k)
        for k in sorted(want - state["set"]):
            c.cmd("SHADER override %s %s" % (k, args.ovr))
        state["set"] = want

    def fixed(subset):
        apply(subset)
        time.sleep(args.settle)
        r, data = c.shot(args.factor)
        if not data:
            raise RuntimeError("SHOT failed: %s" % r)
        state["n"] += 1
        p = save_bytes(args.out, "bisect-%s-%02d.png" % (args.tag, state["n"]), data)
        img = lv.decode_image(data)
        if args.sat:
            v = lv.region_saturation(img, args.sat_region)
            ok = v >= args.sat_min
            print("  %d keys %s: saturation %.3f (min %.3f) -> %s  [%s]" % (len(subset), args.ovr, v, args.sat_min,
                                                                          "FIXED" if ok else "broken", p), file=out)
            return ok
        if ref is not None:
            st = lv.diff_stats(lv.crop(img, args.region), lv.crop(ref, args.region))
            ok = st["mean"] <= args.thresh
            print("  %d keys %s: region mean diff %.1f (<= %.1f) -> %s  [%s]" % (len(subset), args.ovr, st["mean"],
                                                                              args.thresh, "FIXED" if ok else "broken", p),
                  file=out)
            return ok
        a = ask("  %d keys %s -> look at %s : picture fixed? [y/n] " % (len(subset), args.ovr, p)).strip().lower()
        return a.startswith("y")

    return fixed, apply


def run_live(args, out=sys.stdout, connect=None, ask=input):
    connect = connect or (lambda: lv.Live(args.ip, args.port))
    c = connect()
    rc = 0
    try:
        m, rest = args.mode, args.rest
        if m == "list":
            r, body, _ = c.cmd("LIST %s" % (rest[0] if rest else "live"), ("OK LIST", "ERR"))
            for l in body:
                print(l, file=out)
            print(r, file=out)
        elif m == "get":
            r, _, _ = c.cmd("GET %s" % rest[0])
            print(r, file=out)
        elif m == "set":
            if len(rest) % 2:
                raise ValueError("set <WORD> <value> [...]")
            for i in range(0, len(rest), 2):
                r, _, _ = c.cmd("SET %s %s" % (rest[i], rest[i + 1]))
                print(r, file=out)
                rc |= r.startswith("ERR")
        elif m == "shot":
            r, data = c.shot(args.factor)
            if data:
                print("%s -> %s" % (r, save_bytes(args.out, "shot-%s.%s" % (stamp(), r.split()[3]), data)), file=out)
            else:
                print(r, file=out)
                rc = 1
        elif m == "draws":
            r, draws = get_draws(c)
            p = os.path.join(args.out, "draws-%s.txt" % stamp())
            os.makedirs(args.out, exist_ok=True)
            with open(p, "w") as f:
                for d in draws:
                    f.write(" ".join("%s=%s" % kv for kv in d.items()) + "\n")
            fk, vk = lv.keys_of(draws, "frag"), lv.keys_of(draws, "vert")
            print("%s\n%d draws, %d fragment + %d vertex shader keys -> %s" % (r, len(draws), len(fk), len(vk), p), file=out)
            for k in fk:
                print("  " + k, file=out)
        elif m == "shader":
            r, body, _ = c.cmd("SHADER " + " ".join(rest))
            for l in body:
                print(l, file=out)
            print(r, file=out)
            rc = int(r.startswith("ERR"))
        elif m == "inject":
            key, path = rest[0], rest[1]
            stage = key.rsplit(".", 1)[-1]
            if stage not in ("vert", "frag"):
                raise ValueError("key must end in .vert or .frag")
            if path.endswith((".glsl", ".frag", ".vert")):
                data = lv.compile_glsl(path, stage)
            else:
                with open(path, "rb") as f:
                    data = f.read()
            why = lv.dksh_check(data, stage)
            if why:
                raise ValueError("%s: %s" % (path, why))
            r, _, _ = c.cmd("SHADER inject %s %d" % (key, len(data)), payload=data)
            print(r, file=out)
            rc = int(r.startswith("ERR"))
        elif m == "bisect":
            if args.keys:
                with open(args.keys) as f:
                    cands = [l.split()[0] for l in f if l.strip() and not l.startswith("#")]
            else:
                r, draws = get_draws(c)
                cands = lv.keys_of(draws, args.stage)
                print("%s -> %d candidate keys (%s)" % (r, len(cands), args.stage), file=out)
            fixed, apply = oracle(c, args, out, ask)
            print("bisect: baseline (no override)", file=out)
            if fixed([]):
                print("bisect: the picture is already good with no override: nothing to find", file=out)
                return 0
            keys, note = lv.bisect(cands, fixed, log=lambda s: print(s, file=out))
            apply([])
            print("bisect: %s: %s" % (note, " ".join(keys)), file=out)
            with open(os.path.join(args.out, "bisect-%s.txt" % args.tag), "w") as f:
                f.write("mode=%s note=%s\n%s\n" % (args.ovr, note, "\n".join(keys)))
        elif m == "compare":
            rows = []
            for key in rest:
                arms = {}
                for arm, spec in (("A", args.a), ("B", args.b)):
                    if spec.startswith("inject:"):
                        with open(spec[7:], "rb") as f:
                            data = f.read()
                        r, _, _ = c.cmd("SHADER inject %s %d" % (key, len(data)), payload=data)
                    elif spec == "default":
                        r, _, _ = c.cmd("SHADER revert %s" % key)
                    else:
                        r, _, _ = c.cmd("SHADER override %s %s" % (key, spec))
                    if r.startswith("ERR"):
                        raise RuntimeError(r)
                    time.sleep(args.settle)
                    imgs = []
                    for i in range(args.shots):
                        rr, data = c.shot(args.factor)
                        if not data:
                            raise RuntimeError(rr)
                        save_bytes(args.out, "cmp-%s-%s-%s%d.png" % (args.tag, key, arm, i), data)
                        imgs.append(lv.decode_image(data))
                    arms[arm] = imgs
                c.cmd("SHADER revert %s" % key)
                floor = [lv.diff_stats(x, y) for imgs in arms.values() for x, y in zip(imgs, imgs[1:])]
                ab = [lv.diff_stats(x, y) for x, y in zip(arms["A"], arms["B"])]
                hm = lv.heatmap(arms["A"][0], arms["B"][0])
                hp = save_bytes(args.out, "cmp-%s-%s-heat.png" % (args.tag, key), lv.encode_png(*hm))
                avg = lambda L, k: sum(d[k] for d in L) / len(L) if L else float("nan")
                rows.append((key, avg(ab, "max"), avg(ab, "mean"), avg(ab, "pct_over"), min(d["psnr"] for d in ab),
                             avg(floor, "mean"), avg(floor, "pct_over"), hp))
            print("| key | A->B max | mean | %% px>8 | PSNR dB | noise mean | noise %% px>8 | heatmap |", file=out)
            print("|---|---|---|---|---|---|---|---|", file=out)
            for r in rows:
                print("| %s | %.0f | %.2f | %.2f | %.1f | %.2f | %.2f | %s |" % r, file=out)
            with open(os.path.join(args.out, "cmp-%s.tsv" % args.tag), "w") as f:
                for r in rows:
                    f.write("\t".join(str(x) for x in r) + "\n")
    except (ValueError, IndexError, RuntimeError, OSError) as e:
        print("nxdbg: %s" % e, file=sys.stderr)
        rc = 2
    finally:
        c.close()
    return rc


def run(argv=None, out=sys.stdout, connect=Conn, sleep=time.sleep, clock=time.time, live_connect=None, ask=input):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("ip")
    ap.add_argument("mode", choices=("log", "watch", "peek") + LIVE_MODES)
    ap.add_argument("rest", nargs="*")
    ap.add_argument("--port", type=int, default=PORT)
    ap.add_argument("--stats-ms", type=int, default=1000)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--once", action="store_true", help="no auto-reconnect")
    ap.add_argument("--secs", type=float, default=0, help="stop after N seconds (0 = until Ctrl-C)")
    ap.add_argument("--w", action="store_true", help="also print nxab W window lines")
    ap.add_argument("--log", action="store_true", help="watch: also tail the log")
    ap.add_argument("--factor", type=int, default=2, choices=(1, 2, 4), help="shot: 1/f size (2 = 640x360)")
    ap.add_argument("--mode-override", dest="ovr", default="plain", choices=("plain", "base", "off"),
                    help="bisect: override applied to the tested half")
    ap.add_argument("--stage", default="frag", choices=("frag", "vert", "both"))
    ap.add_argument("--keys", help="bisect: candidate keys file (default: DRAWS dump of the current frame)")
    ap.add_argument("--sat", nargs=2, metavar=("X,Y,W,H", "MIN"), help="bisect oracle: region saturation >= MIN = fixed")
    ap.add_argument("--ref", help="bisect oracle: good reference picture (same size)")
    ap.add_argument("--region", default="0,0,99999,99999")
    ap.add_argument("--thresh", type=float, default=12.0)
    ap.add_argument("--settle", type=float, default=0.4, help="seconds after an override before the shot")
    ap.add_argument("--a", default="default")
    ap.add_argument("--b", default="plain")
    ap.add_argument("--shots", type=int, default=3)
    ap.add_argument("--tag", default=None)
    args = ap.parse_args(argv)
    if args.mode in LIVE_MODES:
        args.tag = args.tag or stamp()
        args.sat_region = parse_region(args.sat[0]) if args.sat else None
        args.sat_min = float(args.sat[1]) if args.sat else 0.0
        args.region = parse_region(args.region)
        if args.mode in ("get", "inject") and len(args.rest) < (1 if args.mode == "get" else 2):
            print("nxdbg: %s needs arguments (see --help)" % args.mode, file=sys.stderr)
            return 2
        os.makedirs(args.out, exist_ok=True)
        return run_live(args, out=out, connect=live_connect, ask=ask)
    try:
        cmds = commands(args.mode, args)
    except (ValueError, IndexError) as e:
        print("nxdbg: %s" % e, file=sys.stderr)
        return 2
    os.makedirs(args.out, exist_ok=True)
    path = os.path.join(args.out, "netdbg-%s-%s.log" % (time.strftime("%Y%m%d-%H%M%S"), args.mode))
    t_end = clock() + args.secs if args.secs > 0 else None
    print("nxdbg: %s:%d %s -> %s" % (args.ip, args.port, args.mode, path), file=out)
    rc = 0
    with open(path, "a", encoding="utf-8") as f:
        def save(direction, line):
            f.write("%.3f %s %s\n" % (clock(), direction, line))
            f.flush()

        while True:
            c = None
            try:
                c = connect(args.ip, args.port)
                c.send("HELLO")
                save(">", "HELLO")
                for cmd in cmds:
                    c.send(cmd)
                    save(">", cmd)
                for line in c.lines():
                    if t_end is not None and clock() >= t_end:
                        c.close()
                        return rc
                    if line is None:
                        continue
                    save("<", line)
                    if line.startswith("ERR"):
                        rc = 1
                    s = show(line, args.mode, args)
                    if s is not None:
                        print(s, file=out)
                        out.flush()
                    if args.mode == "peek" and (line.startswith("P ") or line.startswith("ERR")):
                        c.close()
                        return rc
            except KeyboardInterrupt:
                if c is not None:
                    c.close()
                return rc
            except (OSError, ConnectionError) as e:
                if c is not None:
                    c.s.close()
                save("!", "link: %s" % e)
                print("nxdbg: link lost (%s)%s" % (e, "" if args.once else ", reconnecting in 2 s"), file=out)
            if args.once or (t_end is not None and clock() >= t_end):
                return 3
            sleep(2)


if __name__ == "__main__":
    sys.exit(run())
