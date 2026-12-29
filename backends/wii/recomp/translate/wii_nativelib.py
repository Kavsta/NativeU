# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""The Wii native-function library: guest functions replaced by host C, found by their code's SHAPE, for any Wii title.

Nintendo's libraries (the RVL SDK: AX effects, MTX paired-single math, ...) are linked byte for byte into every game, at
other addresses and with another small-data layout. A row names such a function by its shape and gives a host body
(runtime/swhd/wii_nativelib.h) that does the same work without the translation's per-access costs. The design is the Wii
U library's (swhd-base tools/recomp/nativelib.py, "native1"): the same row fields, shape, callee check, words and test
tool, so the two read alike. Used by translate/swhd_wii.py through SWHD's nativefn.transform hook.

- `words`: the function's instruction words (entry to the next entry);
- `crc`: CRC-32 of those words after normalise(): what depends on where things landed is blanked, so the same code in
  another game has the same shape: the displacement of a relative b / bl leaving the function, the low half of a
  `lis rX` and of an addi / ori / load / store based on such an rX or on r2 / r13 (small data), as signatures.py does for
  the system functions. Everything else (registers, structure offsets, branches inside the function) must be equal;
- `variants`: more (words, crc) pairs, the same behaviour in other SDK builds;
- `calls`: {word index of a bl: row name}: that callee must have the named row's shape too;
- `params`: {name: ("sda", i)} the signed displacement of word i, {name: ("abs", i, j)} the address built by the lis at
  word i and the addi at word j: read back from the game's words when the C is written and handed to the body (the
  constants the game's code reads stay where they are, in the game's memory);
- `body`: host C; `%(game)s` names the game's own code (kept as s_X_game), `%(name)s` a param.

Bodies are the translation's arithmetic in the translation's order (bit-exact by construction; both builds compile with
-ffp-contract=off) and check their own preconditions (no hardware address in reach, GQR0 plain floats, ...), handing the
call to the game's code when one fails. tools/check_wii_nativelib.py runs each body against the translation of the
game's function on random inputs.

Words:
- translation: the generic set is on for a title whose configs/<title>/native.txt says `nativelib on`, or with
  WII_RECOMP_NATIVELIB=1; WII_RECOMP_NATIVELIB=0 turns it off for any title; WII_RECOMP_NATIVELIB_OFF=row,row;
- run time (runtime/wii_nativelib.c): WII_NATIVE=0 all rows off, WII_NATIVE_OFF=row,row, WII_NATIVE_<ROW>=0|1 one row,
  WII_NATIVE_COUNT=1 calls + fallbacks per row at the exit and every 262144 calls of a row ("[native] rows: ...").
- per-title rows: configs/<title>/native.txt lines `ADDR row` (where the title expects a row; a row the scan does not
  place there is reported as MISSING, so a profile notices when its code is not the expected one).

No game code is in this file: the shapes are hashes of instruction words, the bodies are written from the behaviour.
"""
import os
import re
import zlib

MIN_WORDS = 12

# --- rows ------------------------------------------------------------------------------------------------------------


class Row:
    def __init__(self, name, words, crc, body=None, calls=None, cold=(), helper="", note="", params=None, variants=(),
                 exact=True):
        self.name, self.words, self.crc, self.body = name, words, crc, body
        self.calls = calls or {}
        self.cold = tuple(cold)
        self.helper, self.note = helper, note
        self.params = params or {}
        self.variants = tuple(variants)  # ((words, crc), ...) other SDK builds of the same behaviour
        self.exact = exact  # False: not bit-exact against the translation: off unless named on (none so far)

    def shapes(self):
        return ((self.words, self.crc),) + self.variants


# Order = row id = runtime/wii_nativelib.c's table order. Append only.
ROWS = [
    # RVL SDK AX effects: the reverb kernel the AX callback runs every 3 ms frame (96 samples x 3 channels: early taps,
    # predelay, 3 combs, 2 allpass, lowpass, allpass, mix; float lines, int buffers). r3 = the three buffers, r4 = the
    # effect's state. The two bl (words 4, 324) are the compiler's register save/restore helpers, which the translation
    # does in place: the body does not call them.
    Row("axfx_reverb_kernel", 329, 0x83E5E2F3,
        params={"k_one": ("sda", 32), "k_k1": ("sda", 36), "k_k2": ("sda", 40), "k_magic": ("sda", 46),
                "k_zero": ("sda", 113)},
        body="""\
    if (__builtin_expect(!nl_axfx_reverb_kernel(c, %(k_one)s, %(k_k1)s, %(k_k2)s, %(k_magic)s, %(k_zero)s), 0)) {
        NL_FALLBACK(%(id)s); %(game)s(c); return;
    }
""", note="RVL SDK AXFX reverb kernel (AX callback, 96 x 3)"),
    # RVL SDK MTX: PSMTXConcat(a, b, ab), paired singles. The constant row (0, 0, 0, 1) is read through lis + addi.
    Row("ps_mtx_concat", 51, 0x44B4E579, params={"k_unit": ("abs", 4, 7)}, body="""\
    if (__builtin_expect(!nl_ps_mtx_concat(c, %(k_unit)s), 0)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }
""", note="RVL SDK PSMTXConcat"),
    # RVL SDK MTX: PSMTXCopy(src, dst), 6 psq_l / psq_st pairs. 13 words: so short that the shape alone is not enough;
    # also its exact words (EXACT_WORDS), which hold no address.
    Row("ps_mtx_copy", 13, 0x90AEAA44, body="""\
    if (__builtin_expect(!nl_ps_mtx_copy(c), 0)) { NL_FALLBACK(%(id)s); %(game)s(c); return; }
""", note="RVL SDK PSMTXCopy"),
]
BY_NAME = {r.name: r for r in ROWS}
ROW_ID = {r.name: i for i, r in enumerate(ROWS)}
# Rows shorter than MIN_WORDS are matched on their exact words too (EXACT_WORDS[name] = CRC of the raw words).
EXACT_WORDS = {"ps_mtx_copy": {0x90AEAA44}}  # row name -> raw CRCs (one per variant)

STATS = {"rows": {}, "shape_miss": 0}
ENABLED = None  # set by configure(); None = not configured (off)

_WORDS = re.compile(r"/\* ([0-9A-F]{8}): ([0-9A-F]{8}) \*/$", re.M)
_HEAD = re.compile(r"void (f_[0-9A-F]{8})\(Cpu\* __restrict c\) \{\n")

BRANCH, ADDI, ADDIS, ORI = 18, 14, 15, 24
LOADS_AND_STORES = set(range(32, 56))
SMALL_DATA = {2, 13}


def _branch_target(addr, w):
    li = w & 0x03FFFFFC
    if li & 0x02000000:
        li -= 0x04000000
    return (addr + li) & 0xFFFFFFFF


RA_DEST = set(range(20, 32))  # rlwimi .. andis., and opcode 31's logical forms: the result goes to the rA field


def normalise(words, start=0):
    """the words as the shape sees them (see the module text); start = the function's address (for b / bl targets).
    A lis's low half is blanked only when the register is then used as an address (addi / ori / load / store based on
    it) before anything else writes it; a lis that loads a plain constant keeps it. r0 is never an address base."""
    out, lis, blank = [], {}, set()  # lis: register -> index of the lis word that set it
    end = start + 4 * len(words)
    for k, w in enumerate(words):
        op, d, a = w >> 26, (w >> 21) & 31, (w >> 16) & 31
        writes, keep = {d}, None
        if op == BRANCH:
            writes = set()
            if not w & 2:
                t = _branch_target(start + 4 * k, w)
                if w & 1 or not start <= t < end:
                    w &= 0xFC000003
        elif op == ADDIS and a == 0:
            writes = set()
            if d:
                keep = (d, k)
        elif op == ORI and d in lis:  # ori rA, rS, lo: rS is the d field here
            blank.add(lis[d])
            w &= 0xFFFF0000
            writes = {a}
            keep = (a, lis[d])
        elif op == ADDI and a and (a in lis or a in SMALL_DATA):
            if a in lis:
                blank.add(lis[a])
                keep = (d, lis[a])
            w &= 0xFFFF0000
        elif op in LOADS_AND_STORES and a and (a in lis or a in SMALL_DATA):
            if a in lis:
                blank.add(lis[a])
            w &= 0xFFFF0000
        if op in RA_DEST:
            writes = writes | {a}
        for r in writes:
            lis.pop(r, None)
        if keep:
            lis[keep[0]] = keep[1]
        out.append(w)
    for k in blank:
        out[k] &= 0xFFFF0000
    return out


def shape(words, start=0):
    return len(words), zlib.crc32(b"".join(w.to_bytes(4, "big") for w in normalise(words, start)))


def raw_crc(words):
    return zlib.crc32(b"".join(w.to_bytes(4, "big") for w in words))


def _s16(v):
    v &= 0xFFFF
    return v - 0x10000 if v & 0x8000 else v


def param_values(row, words):
    out = {}
    for name, p in row.params.items():
        if p[0] == "sda":
            out[name] = "%d" % _s16(words[p[1]])
        elif p[0] == "abs":
            hi, lo = words[p[1]], words[p[2]]
            lo_v = (lo & 0xFFFF) if lo >> 26 == ORI else _s16(lo)
            out[name] = "0x%08Xu" % ((((hi & 0xFFFF) << 16) + lo_v) & 0xFFFFFFFF)
        else:
            raise ValueError("%s: unknown param kind %r" % (row.name, p[0]))
    return out


def configure(title_on, env=None):
    """the rows on for this translation: the title's profile, then WII_RECOMP_NATIVELIB(_OFF)"""
    global ENABLED
    env = os.environ if env is None else env
    on = {"1": True, "0": False}.get(env.get("WII_RECOMP_NATIVELIB", ""), bool(title_on))
    off = {x.strip() for x in env.get("WII_RECOMP_NATIVELIB_OFF", "").split(",") if x.strip()}
    unknown = off - set(BY_NAME)
    if unknown:
        raise ValueError("WII_RECOMP_NATIVELIB_OFF: unknown rows %s" % ", ".join(sorted(unknown)))
    ENABLED = {r.name for r in ROWS if on and r.name not in off and r.exact and r.crc}
    STATS["rows"].clear()
    STATS["shape_miss"] = 0
    return ENABLED


def has_shape(row, words, start):
    if (len(words), shape(words, start)[1]) not in row.shapes():
        return False
    if row.words < MIN_WORDS or row.name in EXACT_WORDS:
        return raw_crc(words) in EXACT_WORDS.get(row.name, ())
    return True


def matches(row, words_at, addr, depth=0):
    """True when the function at addr has the row's shape, and so do the callees it names. words_at(addr, n) gives n
    instruction words (or None past the text)."""
    if depth > 4:
        return False
    for n, _ in row.shapes():
        words = words_at(addr, n)
        if words and len(words) == n and has_shape(row, words, addr):
            break
    else:
        return False
    for i, callee in row.calls.items():
        if words[i] >> 26 != BRANCH or words[i] & 2 or not words[i] & 1:
            return False
        if not matches(BY_NAME[callee], words_at, _branch_target(addr + 4 * i, words[i]), depth + 1):
            return False
    return True


def text_words(text):
    """(address, words) of a function's C text, its words in order once each (None if they are not contiguous)"""
    seen = []
    for a, w in _WORDS.findall(text):
        a = int(a, 16)
        if not seen or seen[-1][0] != a:
            seen.append((a, int(w, 16)))
    if not seen:
        return None, None
    start = seen[0][0]
    if any(a != start + 4 * k for k, (a, _) in enumerate(seen)):
        return start, None
    return start, [w for _, w in seen]


def row_for(text, words_at=None):
    """the row (on in this translation) whose shape the function's C text has, or None"""
    if not ENABLED:
        return None
    addr, words = text_words(text)
    if not words:
        return None
    for r in ROWS:
        if r.name not in ENABLED or r.body is None:
            continue
        if not any(len(words) == n for n, _ in r.shapes()) or not has_shape(r, words, addr):
            continue
        if r.calls and (words_at is None or not matches(r, words_at, addr)):
            STATS["shape_miss"] += 1
            continue
        STATS["rows"].setdefault(r.name, []).append(addr)
        return r
    return None


RUNTIME_INCLUDE = '#include "../../runtime/swhd/wii_nativelib.h"\n'


def body_text(row, addr, head, game_text, words):
    """the replacement: the game's code kept as s_X_game (cold: the run-time word's and the guards' way back), then the
    host body behind the row's run-time state"""
    game_name = "s_%08X_game" % addr
    game = "static __attribute__((noinline, cold)) " + game_text.replace(head, "void %s(Cpu* __restrict c) {\n" % game_name, 1)
    rid = ROW_ID[row.name]
    values = dict(param_values(row, words), game=game_name, id=rid)
    check = ("    if (__builtin_expect(wii_nl_state[%d] != 1, 0) && !wii_nl_on(%d)) { %s(c); return; }\n"
             "    if (__builtin_expect(wii_nl_count, 0)) wii_nl_hit(%d);\n" % (rid, rid, game_name, rid))
    enter = "    PPC_ENTER_FN(0x%08Xu, f_%08X);\n" % (addr, addr)
    return (RUNTIME_INCLUDE + row.helper + game + "\n" + head + enter + check +
            "    /* wii_nativelib row %s at %08X */\n" % (row.name, addr) + row.body % values + "}")


_PLACED = re.compile(r"/\* wii_nativelib row ([a-z0-9_]+) at ([0-9A-F]{8}) \*/")


def collect(text):
    """the rows placed in a generated file (the translator may write functions in worker processes, whose STATS the
    parent never sees): fills STATS from the text"""
    for name, a in _PLACED.findall(text):
        at = STATS["rows"].setdefault(name, [])
        if int(a, 16) not in at:
            at.append(int(a, 16))


def transform(text, words_at=None):
    """a function's C text as SWHD's recomp.py wrote it, or its replacement (None: not a row)"""
    h = _HEAD.search(text)
    if not h or h.start() != 0:
        return None
    row = row_for(text, words_at)
    if row is None:
        return None
    addr, words = text_words(text)
    return body_text(row, addr, h.group(0), text, words)


def title_rows(path):
    """configs/<title>/native.txt: ([(address, row name)], generic set on?). Lines `ADDR row  # comment`, `nativelib on`"""
    out, on = [], False
    if not path or not os.path.exists(path):
        return out, on
    with open(path) as f:
        lines = f.read().splitlines()
    for ln in lines:
        ln = ln.split("#", 1)[0].strip()
        if not ln:
            continue
        parts = ln.split()
        if len(parts) < 2:
            raise ValueError("%s: line %r: want `ADDR row` or `nativelib on|off`" % (path, ln))
        a, name = parts[:2]
        if a == "nativelib":
            if name not in ("on", "off"):
                raise ValueError("%s: `nativelib %s`: on or off" % (path, name))
            on = name == "on"
            continue
        if name not in BY_NAME:
            raise ValueError("%s: unknown row %s" % (path, name))
        out.append((int(a, 16), name))
    return out, on


def report(expected=()):
    """lines for the translation's log: rows placed, and title rows the scan did not place"""
    if ENABLED is None:
        return "wii native library: not configured\n"
    lines = ["wii native library (wii_nativelib.py): %s" % ("on, %d rows" % len(ENABLED) if ENABLED else "off")]
    for r in ROWS:
        at = STATS["rows"].get(r.name, [])
        lines.append("  %-22s %s" % (r.name, " ".join("%08X" % a for a in at) if at else "-"))
    placed = {(a, n) for n, v in STATS["rows"].items() for a in v}
    for a, n in expected:
        if n in ENABLED and (a, n) not in placed:
            lines.append("  MISSING title row %s at %08X (its code differs from the row's shape)" % (n, a))
    if STATS["shape_miss"]:
        lines.append("  shapes whose callees differ: %d" % STATS["shape_miss"])
    return "\n".join(lines) + "\n"
