# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""(kirbyhotfn) Two translation words for float-heavy game functions with calls, each default off, each exact.

WII_SWHD_WB_CLEAN=1: SWHD's register-locals pass for functions with calls (swhd-base tools/recomp/leaflocal.py, its
  word WWHD_RECOMP_WB_CLEAN, set here before SWHD's modules load) stores each register dirty at a direct call as a
  plain store and counts nothing dirty after a call that surely runs. Without it the callee-saved registers and the
  volatile ones a callee leaves alone are written as PPC_WB_SAVED (stored in this title's WII_SWHD_WB_SAVED build)
  but stay "dirty", so every later call stores them again: a game loop holding 25 float registers (both halves) and
  25 integer ones stored ~70 unchanged values before each of its calls. The register file at each call holds the same
  values as without the word (what was clean is already there: stored before, or loaded and not changed since; a
  callee keeps the callee-saved ones, by the EABI that every call's PPC_KEEP_R already trusts in this build, and the
  ones it doesn't touch). Needs a translator with the word (swhd-base base/kirby-hotfn or later).

WII_SWHD_MFCR_BIT=1: `rA = ppc_mfcr(c);` directly followed by `rA = rotl32(rA, n) & 0x00000001u;` (mfcr then rlwinm
  taking one bit: the compiler's form of a comparison's truth value, `(a < b)` of floats through cror/mfcr) becomes
  `rA = PPC_MFCR_BIT(c, n);` (swhd_ppc.h: CR bit (n + 31) & 31 from c->crb, the byte's low bit, as ppc_mfcr packs it).
  The mfcr's value is dead (overwritten by the next line, no label between). On the A57 ppc_mfcr's four 8-byte loads
  just after a compare's byte stores miss store forwarding: the stall was 13 % of the hottest game function's samples.

Check form (a dev translation, never shipped): WII_SWHD_HOTFN_CHECK=1 with either word: every call compares each
register held clean with the register file (PPC_WB_CHECK_R / _F), and PPC_MFCR_BIT computes ppc_mfcr's bit too and
compares; "hotfn-check" lines on stderr (swhd_ppc.h WII_SWHD_HOTFN_CHECK).
Mutants for tests: WII_SWHD_MFCR_BIT_MUTANT=off1 (the bit one place off), label (a label between taken too).
"""
import os
import re
from pathlib import Path

MUTANT = os.environ.get("WII_SWHD_MFCR_BIT_MUTANT", "")


def wb_clean():
    return os.environ.get("NATIVEU_WII_SWHD_WB_CLEAN", os.environ.get("WII_SWHD_WB_CLEAN", "0")) == "1"


def mfcr_bit():
    return os.environ.get("NATIVEU_WII_SWHD_MFCR_BIT", os.environ.get("WII_SWHD_MFCR_BIT", "0")) == "1"


def checking():
    return os.environ.get("WII_SWHD_HOTFN_CHECK", "0") == "1" and (wb_clean() or mfcr_bit())


def setup_env():
    """Before SWHD's modules are imported: its word only through this title's word."""
    if wb_clean():
        os.environ["WWHD_RECOMP_WB_CLEAN"] = "1"
        if checking():
            os.environ["WWHD_RECOMP_WB_CLEAN_CHECK"] = "1"
        else:
            os.environ.pop("WWHD_RECOMP_WB_CLEAN_CHECK", None)
    else:
        os.environ.pop("WWHD_RECOMP_WB_CLEAN", None)
        os.environ.pop("WWHD_RECOMP_WB_CLEAN_CHECK", None)


def check_translator(leaflocal):
    """after SWHD's modules loaded: a translator without the word can't honour it"""
    if wb_clean() and not getattr(leaflocal, "WB_CLEAN", False):
        raise SystemExit("swhd_wii.py: WII_SWHD_WB_CLEAN=1 needs a translator with WWHD_RECOMP_WB_CLEAN "
                         "(swhd-base base/kirby-hotfn): this one has none")


def defines():
    """swhd_funcs.h lines (the run log's build options name them; the check form's macros)"""
    out = ""
    if wb_clean():
        out += "#define WII_SWHD_WB_CLEAN 1\n"
    if mfcr_bit():
        out += "#define WII_SWHD_MFCR_BIT 1\n"
    if checking():
        out += "#define WII_SWHD_HOTFN_CHECK 1\n"
    return out


_MFCR = re.compile(r"^(?P<ind>[ \t]*)(?P<reg>r\d+|c->r\[\d+\]) = ppc_mfcr\(c\);(?P<tail> /\* [0-9A-F]{8}: [0-9A-F]{8} \*/)\s*$")


def _bit_line(reg):
    return re.compile(r"^(?P<ind>[ \t]*)" + re.escape(reg) + r" = rotl32\(" + re.escape(reg) +
                      r", (?P<n>\d+)\) & 0x00000001u;(?P<rest>.*)$")


def transform(text, counts):
    lines = text.split("\n")
    i = 0
    while i < len(lines) - 1:
        m = _MFCR.match(lines[i])
        if m:
            counts["mfcr"] += 1
            nxt = i + 1
            if MUTANT == "label" and nxt + 1 < len(lines) and re.match(r"^L_[0-9A-F]{8}: ;$", lines[nxt]):
                nxt += 1  # (the mutant: past a label)
            b = _bit_line(m.group("reg")).match(lines[nxt])
            if b and 1 <= int(b.group("n")) <= 31:
                n = int(b.group("n"))
                if MUTANT == "off1":
                    n = n % 31 + 1
                lines[i] = "%s;%s" % (m.group("ind"), m.group("tail"))
                lines[nxt] = "%s%s = PPC_MFCR_BIT(c, %d);%s" % (b.group("ind"), m.group("reg"), n, b.group("rest"))
                counts["bit"] += 1
                i = nxt + 1
                continue
        i += 1
    return "\n".join(lines)


def apply(generated):
    """After swhd_wii.py has written the title (and the Yoshi model / fifo passes theirs)."""
    generated = Path(generated)
    counts = {"mfcr": 0, "bit": 0}
    if mfcr_bit():
        for path in sorted(generated.glob("swhd_code_*.c")) + [generated / "swhd_inline_leaves.h"]:
            if path.exists():
                text = path.read_text()
                new = transform(text, counts)
                if new != text:
                    path.write_text(new)
        line = "hotfn: WII_SWHD_MFCR_BIT=1: %d of %d mfcr one bit" % (counts["bit"], counts["mfcr"])
        if MUTANT:
            line += " (MUTANT %s, a test build)" % MUTANT
        print(line)
    if wb_clean():
        print("hotfn: WII_SWHD_WB_CLEAN=1 (translator word WWHD_RECOMP_WB_CLEAN)")
    if checking():
        print("hotfn: check form (WII_SWHD_HOTFN_CHECK=1: a dev build)")
    d = defines()
    if d:
        funcs = generated / "swhd_funcs.h"
        funcs.write_text(d + funcs.read_text())
    return counts
