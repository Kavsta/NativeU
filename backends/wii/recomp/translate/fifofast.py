# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""WII_SWHD_FIFO_FAST=1 (translation word, default off): the game's stores to the write-gather port inline.

A Wii game sends its drawing commands by storing to 0xCC008000 (lis rX, 0xCC01; stw / stfs / sth / stb rS,
-0x8000(rX)): with the linear pipe (gx_fifo.c, NX_WII_LINEAR_PIPE) each such store is cpu.h pipe_append's first
branch, two loads, a test and a store, but it is reached through the checked accessor's hardware test and a call
to swhd_hw_st (the vector calling convention's frame on the way out). After SWHD's translation (and the Yoshi model's
renames), this pass rewrites, in the generated title text:

  - a run: two or more consecutive instruction lines, each one store `{ uint32_t ea = B + 0xFFFF8000u; stN(ea, V); }`
    or `stN(B + 0xFFFF8000u, V);` (st8 / st16 / st32 / stf32, the checked accessors), with the same base text B and a
    plain value V (a local, c->r[n], a float conversion of a local): one swhd_fifo_room test of the whole run's
    bytes, then the bytes, then lin_at once; else the original lines, unchanged, one by one;
  - any other such store (one alone, or inside a line with other statements): swhd_fifo_stN, the same window test
    for its own bytes, else the original accessor.

The runtime half is swhd/swhd_ppc.h (WII_SWHD_FIFO_FAST, defined in swhd_funcs.h by this pass). The address is
tested at run time (0xCC008000-0xCC008FFF, pipe_append's own test), so a line picked by its text whose base isn't
the port at run time takes the original path: nothing here has to prove the base. 8-byte stores (stfd: two hw_write
calls, not pipe_append) and paired-single stores keep their accessors. Unchecked (Yoshi-model) accessors, the stack
forms (st32s ...) and emit.py's kept functions are never touched. Word off: this pass doesn't run (same files).
Check form (a dev translation, never shipped): WII_FIFO_FAST_CHECK=1 with the word: a run writes its bytes, puts lin_at
back, then the original lines run as they are (the game sees the word-off path), and the window's bytes are compared
with the run's (swhd_ppc.h WII_SWHD_FIFO_CHECK; single stores the same way): "fifo-check" lines on stderr.
Mutants for tests: WII_FIFO_FAST_MUTANT=room (a run asks for its bytes less the last store's), base (a run joins
lines of different bases), any (a run takes any value text).
"""
import os
import re
from pathlib import Path

MUTANT = os.environ.get("WII_FIFO_FAST_MUTANT", "")
DEFINE = "#define WII_SWHD_FIFO_FAST 1\n"
CHECK_DEFINE = "#define WII_SWHD_FIFO_CHECK 1\n"


def checking():
    return os.environ.get("WII_FIFO_FAST_CHECK", "0") == "1"

BYTES = {"st8": 1, "st16": 2, "st32": 4, "stf32": 4}
PUT = {"st8": "swhd_fifo_put8", "st16": "swhd_fifo_put16", "st32": "swhd_fifo_put32", "stf32": "swhd_fifo_putf32"}
_BASE = r"(?:[A-Za-z_]\w*|c->r\[\d+\])"
_TAIL = r"(?P<tail> /\* [0-9A-F]{8}: [0-9A-F]{8} \*/)\s*$"
_EA_LINE = re.compile(r"^(?P<ind>[ \t]*)\{ uint32_t ea = (?P<base>" + _BASE + r") \+ 0xFFFF8000u; "
                      r"(?P<op>st8|st16|st32|stf32)\(ea, (?P<val>[^;{}]*)\); \}" + _TAIL)
_DIRECT_LINE = re.compile(r"^(?P<ind>[ \t]*)(?P<op>st8|st16|st32|stf32)\((?P<base>" + _BASE + r") \+ 0xFFFF8000u, "
                          r"(?P<val>[^;{}]*)\);" + _TAIL)
# values a run may evaluate in its own order: locals, the register file, a local's single conversion / a cut
_ID = r"(?!ea\b)[A-Za-z_]\w*"
_VALUE = re.compile(r"^(?:" + _ID + r"|c->[rfp]\[\d+\]|f32_as_u32\(\(float\)" + _ID + r"\)|\(uint(?:8|16|32)_t\)" + _ID + r")$")
# a store to the port's displacement anywhere (one store alone, or inside a longer line)
_EA_CALL = re.compile(r"(\{ uint32_t ea = " + _BASE + r" \+ 0xFFFF8000u; )(st8|st16|st32|stf32)\(ea, ")
_DIRECT_CALL = re.compile(r"(?<![\w.>])(st8|st16|st32|stf32)\((" + _BASE + r" \+ 0xFFFF8000u, )")


def active():
    return os.environ.get("WII_SWHD_FIFO_FAST", "0") == "1"


def run_line(line):
    """(indent, base, op, value) for a line that may join a run, else None."""
    m = _EA_LINE.match(line) or _DIRECT_LINE.match(line)
    if not m:
        return None
    if not _VALUE.match(m.group("val")) and MUTANT != "any":
        return None
    return m.group("ind"), m.group("base"), m.group("op"), m.group("val")


def emit_run(lines, parsed):
    ind, base = parsed[0][0], parsed[0][1]
    total = sum(BYTES[p[2]] for p in parsed)
    if MUTANT == "room":
        total -= BYTES[parsed[-1][2]]
    puts, at = [], 0
    for _, _, op, val in parsed:
        puts.append("%s(fq_ + %d, %s);" % (PUT[op], at, val))
        at += BYTES[op]
    if checking():
        head = "%s{ uint8_t* fq_ = swhd_fifo_room(%s + 0xFFFF8000u, %du); if (fq_) { %s swhd_fifo_check_begin(fq_, %d); }\n" % (
            ind, base, total, " ".join(puts), at)
        return head + "".join(lines) + "%sif (fq_) swhd_fifo_check_end(fq_, %d); } /* fifo run %d (check) */\n" % (ind, at, len(lines))
    head = "%s{ uint8_t* fq_ = swhd_fifo_room(%s + 0xFFFF8000u, %du); if (__builtin_expect(fq_ != 0, 1)) { %s " \
           "swhd_fifo_done(fq_ + %d); } else {\n" % (ind, base, total, " ".join(puts), at)
    return head + "".join(lines) + "%s} } /* fifo run %d */\n" % (ind, len(lines))


def single(line, counts):
    n = [0]

    def ea_form(m):
        n[0] += 1
        return m.group(1) + "swhd_fifo_" + m.group(2) + "(ea, "

    def direct(m):
        n[0] += 1
        return "swhd_fifo_" + m.group(1) + "(" + m.group(2)

    line = _DIRECT_CALL.sub(direct, _EA_CALL.sub(ea_form, line))
    counts["single"] += n[0]
    return line


def transform(text, counts):
    lines = text.splitlines(keepends=True)
    out, i = [], 0
    while i < len(lines):
        first = run_line(lines[i])
        if first is None:
            out.append(single(lines[i], counts))
            i += 1
            continue
        j, parsed = i + 1, [first]
        while j < len(lines):
            p = run_line(lines[j])
            if p is None or (p[1] != first[1] and MUTANT != "base"):
                break
            parsed.append(p)
            j += 1
        if len(parsed) >= 2:
            out.append(emit_run(lines[i:j], parsed))
            counts["runs"] += 1
            counts["run_stores"] += len(parsed)
            counts["run_bytes"] += sum(BYTES[p[2]] for p in parsed)
        else:
            out.append(single(lines[i], counts))
        i = j
    return "".join(out)


def apply(generated):
    """After swhd_wii.py has written the title (and yoshicpu.py its renames)."""
    generated = Path(generated)
    counts = {"runs": 0, "run_stores": 0, "run_bytes": 0, "single": 0}
    for path in sorted(generated.glob("swhd_code_*.c")) + [generated / "swhd_inline_leaves.h"]:
        if path.exists():
            path.write_text(transform(path.read_text(), counts))
    funcs = generated / "swhd_funcs.h"
    funcs.write_text(DEFINE + (CHECK_DEFINE if checking() else "") + funcs.read_text())
    line = ("fifo: WII_SWHD_FIFO_FAST=1: runs %d (%d stores, %d bytes), single stores %d" %
            (counts["runs"], counts["run_stores"], counts["run_bytes"], counts["single"]))
    if checking():
        line += " (check form: a dev build)"
    if MUTANT:
        line += " (MUTANT %s, a test build)" % MUTANT
    print(line)
    return counts
