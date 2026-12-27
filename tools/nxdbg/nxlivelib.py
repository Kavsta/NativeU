"""nxlivelib: request/response client + pure helpers for the NWIIU_NX_NETDBG=1 live commands
(SET/GET/LIST, SHOT, SHADER override/inject/revert/clear/list, DRAWS dump). Used by nxdbg.py; stdlib only.

Pure parts (unit-tested in test_nxlive.py on synthetic data): PNG/PPM decode + PNG encode, picture diff stats and
heatmap, DRAWS line parsing, bisect over shader keys, region saturation / reference oracles.
"""
import math
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import zlib

PORT = 28780
NOISE = ("L ", "S ", "W ", "D ", "V ")  # async lines the server interleaves


# ---------------------------------------------------------------- pictures
def decode_image(data):
    """PNG (8-bit RGB/RGBA, any filter) or binary PPM -> (w, h, bytes RGB)."""
    if data[:2] == b"P6":
        parts, i = [], 2
        while len(parts) < 3:
            while data[i:i + 1].isspace():
                i += 1
            j = i
            while not data[j:j + 1].isspace():
                j += 1
            parts.append(int(data[i:j]))
            i = j
        w, h, _ = parts
        i += 1
        return w, h, bytes(data[i:i + w * h * 3])
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG / PPM")
    o, idat, w = 8, b"", 0
    while o < len(data):
        n = struct.unpack(">I", data[o:o + 4])[0]
        t = data[o + 4:o + 8]
        body = data[o + 8:o + 8 + n]
        if zlib.crc32(data[o + 4:o + 8 + n]) & 0xFFFFFFFF != struct.unpack(">I", data[o + 8 + n:o + 12 + n])[0]:
            raise ValueError("PNG chunk CRC")
        if t == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
            if depth != 8 or ctype not in (2, 6):
                raise ValueError("PNG: only 8-bit RGB/RGBA")
            bpp = 3 if ctype == 2 else 4
        elif t == b"IDAT":
            idat += body
        o += 12 + n
    raw = zlib.decompress(idat)
    stride = w * bpp
    out, prev = bytearray(), bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
        prev = line
        if bpp == 3:
            out += line
        else:
            for x in range(w):
                out += line[x * 4:x * 4 + 3]
    return w, h, bytes(out)


def encode_png(w, h, rgb):
    raw = b"".join(b"\x00" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(t, body):
        return struct.pack(">I", len(body)) + t + body + struct.pack(">I", zlib.crc32(t + body) & 0xFFFFFFFF)

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def diff_stats(a, b, thresh=8):
    """a, b = (w, h, rgb). Per-pixel max-channel abs diff: max, mean, % pixels > thresh, PSNR (dB, inf if equal)."""
    (w, h, pa), (w2, h2, pb) = a, b
    if (w, h) != (w2, h2):
        raise ValueError("size differs: %dx%d vs %dx%d" % (w, h, w2, h2))
    n = w * h
    mx, tot, over, se = 0, 0, 0, 0
    for i in range(n):
        d0 = abs(pa[3 * i] - pb[3 * i])
        d1 = abs(pa[3 * i + 1] - pb[3 * i + 1])
        d2 = abs(pa[3 * i + 2] - pb[3 * i + 2])
        d = max(d0, d1, d2)
        mx = max(mx, d)
        tot += d
        over += d > thresh
        se += d0 * d0 + d1 * d1 + d2 * d2
    mse = se / (3.0 * n) if n else 0.0
    psnr = float("inf") if mse == 0 else 10 * math.log10(255.0 * 255.0 / mse)
    return {"max": mx, "mean": tot / n if n else 0.0, "pct_over": 100.0 * over / n if n else 0.0, "psnr": psnr}


def heatmap(a, b, gain=4):
    """Grey copy of a with the per-pixel diff in red (x gain)."""
    (w, h, pa), (_, _, pb) = a, b
    out = bytearray(w * h * 3)
    for i in range(w * h):
        d = max(abs(pa[3 * i + k] - pb[3 * i + k]) for k in range(3))
        g = (pa[3 * i] + pa[3 * i + 1] + pa[3 * i + 2]) // 12
        out[3 * i] = min(255, g + d * gain)
        out[3 * i + 1] = g
        out[3 * i + 2] = g
    return w, h, bytes(out)


def region_saturation(img, region):
    """Mean HSV saturation (0..1) inside region (x, y, w, h) of img."""
    w, h, p = img
    x0, y0, rw, rh = region
    tot, n = 0.0, 0
    for y in range(max(0, y0), min(h, y0 + rh)):
        for x in range(max(0, x0), min(w, x0 + rw)):
            r, g, b = p[3 * (y * w + x):3 * (y * w + x) + 3]
            mx, mn = max(r, g, b), min(r, g, b)
            tot += 0.0 if mx == 0 else (mx - mn) / mx
            n += 1
    return tot / n if n else 0.0


def crop(img, region):
    w, h, p = img
    x0, y0, rw, rh = region
    out = bytearray()
    for y in range(y0, min(h, y0 + rh)):
        out += p[3 * (y * w + x0):3 * (y * w + min(w, x0 + rw))]
    return min(w, x0 + rw) - x0, min(h, y0 + rh) - y0, bytes(out)


# ---------------------------------------------------------------- DRAWS
def parse_draw(line):
    """'R 5 pass=3 rt=640x360 ... fs=<hex> fsv=af ...' -> dict (strings, ints where numeric)."""
    t = line.split()
    if not t or t[0] != "R":
        return None
    d = {"i": int(t[1])}
    for kv in t[2:]:
        if "=" in kv:
            k, v = kv.split("=", 1)
            d[k] = int(v) if v.isdigit() else v
    return d


def keys_of(draws, stage="frag"):
    """Unique shader keys of a draw list in first-use order: '<hex>.frag' / '<hex>.vert'."""
    seen, out = set(), []
    for d in draws:
        for st, f in (("frag", "fs"), ("vert", "vs")):
            if stage not in (st, "both"):
                continue
            k = "%s.%s" % (d.get(f), st)
            if d.get(f) and d.get(f) != "0" * 16 and k not in seen:
                seen.add(k)
                out.append(k)
    return out


# ---------------------------------------------------------------- bisect
def bisect(cands, fixed, log=lambda s: None):
    """Smallest set of keys whose override fixes the picture.
    fixed(subset) -> True when overriding exactly `subset` gives the good picture.
    Returns (keys, note). Single culprit: log2(n)+1 tests. Two culprits split across halves: stops with both halves'
    remainder and says so (overriding either half alone does not fix it)."""
    cands = list(cands)
    if not cands:
        return [], "no candidates"
    if not fixed(cands):
        return [], "overriding all %d keys does not fix it: the cause is not in this set / mode" % len(cands)
    cur = cands
    while len(cur) > 1:
        half = len(cur) // 2
        lo, hi = cur[:half], cur[half:]
        log("bisect: %d keys left, testing %d" % (len(cur), len(lo)))
        if fixed(lo):
            cur = lo
        elif fixed(hi):
            cur = hi
        else:
            return cur, "needs keys from both halves (more than one culprit / interaction): %d keys" % len(cur)
    return cur, "found"


# ---------------------------------------------------------------- client
class Live:
    """One connection; cmd() sends a line and returns (reply line, other lines, binary payload)."""

    def __init__(self, host, port=PORT, timeout=8.0, sock=None):
        self.s = sock or socket.create_connection((host, port), timeout=timeout)
        self.s.settimeout(timeout)
        self.buf = b""
        self.noise = []
        self.cmd("HELLO", ("HELLO", "ERR"))

    def _line(self):
        while b"\n" not in self.buf:
            d = self.s.recv(65536)
            if not d:
                raise ConnectionError("server closed")
            self.buf += d
        ln, self.buf = self.buf.split(b"\n", 1)
        return ln.decode("utf-8", "replace").rstrip("\r")

    def _bytes(self, n):
        while len(self.buf) < n:
            d = self.s.recv(max(65536, n - len(self.buf)))
            if not d:
                raise ConnectionError("server closed")
            self.buf += d
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def send(self, line, payload=b""):
        self.s.sendall((line + "\n").encode("ascii") + payload)

    def cmd(self, line, until=("OK", "ERR", "G ", "B ", "BYE"), payload=b""):
        self.send(line, payload)
        body = []
        while True:
            ln = self._line()
            if ln.startswith(NOISE):
                self.noise.append(ln)
                continue
            if ln.startswith("B "):  # B shot <n> <fmt> <w> <h> ...
                return ln, body, self._bytes(int(ln.split()[2]))
            if ln.startswith(tuple(until)):
                return ln, body, b""
            body.append(ln)

    def shot(self, factor=2, ppm=False):
        """-> (reply, bytes); waits out the 1/s rate limit once."""
        for _ in range(3):
            r, _, data = self.cmd("SHOT %d%s" % (factor, " ppm" if ppm else ""))
            if r.startswith("B "):
                return r, data
            if "one per second" in r:
                time.sleep(1.05)
                continue
            return r, b""
        return r, b""

    def close(self):
        try:
            self.send("QUIT")
        except OSError:
            pass
        self.s.close()


def compile_glsl(path, stage, uam=None):
    """deko3d-ready GLSL (as nx_dksh_build --glsl emits it) -> DKSH bytes via uam (devkitPro tools/bin/uam)."""
    uam = uam or os.environ.get("NXDBG_UAM") or shutil.which("uam") or os.path.join(
        os.environ.get("DEVKITPRO", "/opt/devkitpro"), "tools", "bin", "uam")
    with tempfile.TemporaryDirectory() as td:
        out = os.path.join(td, "x.dksh")
        subprocess.run([uam, "-s", stage, "-o", out, path], check=True)
        with open(out, "rb") as f:
            return f.read()


def dksh_check(data, stage):
    """Same rules as the console (nx/shader_ovr.h dksh_ok); returns '' or why."""
    if len(data) < 24:
        return "too short"
    if len(data) > 1 << 20:
        return "larger than 1 MiB"
    magic, hsz, csz, code, poff, nprog = struct.unpack("<6I", data[:24])
    if magic != 0x48534B44:
        return "not a DKSH (magic)"
    if hsz < 24 or hsz > csz or code == 0 or csz + code > len(data):
        return "bad sizes"
    if nprog != 1:
        return "expected exactly one program"
    if poff + 4 > csz:
        return "program header outside the control section"
    t = struct.unpack("<I", data[poff:poff + 4])[0]
    want = {"vert": 0, "frag": 1}[stage]
    if t != want:
        return "stage does not match (program type %d)" % t
    return ""
