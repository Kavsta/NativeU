# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Entry hooks (kirbygoto, 2026-12-30): a call into the runtime at the entry of a few named guest functions.

Translation word: --entry-hooks FILE (or WII_SWHD_ENTRY_HOOKS=FILE), default off. Off, nothing in the generated text
changes. FILE is a title's profile (configs/<title>/goto.txt): lines `hook ADDR ROLE` name the guest functions; every
other line is the profile's own (the runtime reads them, platform/switch/src/nx_goto_logic.c). Addresses only, no
game code. (kirbysmooth) Lines `skip ADDR ROLE [R3]` name functions the runtime may leave out: their first line is
`if (PPC_ENTRY_SKIP(c, 0xADDRu)) return;` (runtime/smooth.c decides and sets r3; the pointer is 0 until it asks).

On, after every other pass (swhd_wii.py main):
  - each named function's body (swhd_code_*.c, `void s_ADDR(Cpu* ...) {`) gets `PPC_ENTRY_HOOK(c, 0xADDRu);` as its
    first line: before the interrupt check and before the arguments are read into locals, so a hook that changes
    c->r[3..] changes what the function sees. A function not found exactly once, or one the translator inlines as a
    leaf (swhd_inline_leaves.h: its inlined copies would skip the hook), stops the translation;
  - the last glue part defines the hook pointer (runtime/swhd/swhd_ppc.h: wii_entry_hook, 0 until the runtime sets
    it) and wii_entry_hook_profile, the profile's text without comments, for the runtime to read.
Cost when the pointer is 0: one load and a branch at each hooked entry (functions called once per scene).

(kirby3p) More profiles: --entry-hooks-extra FILE[,FILE...] (or WII_SWHD_ENTRY_HOOKS_EXTRA), default none. Their
`hook` and `skip` lines are applied with the first profile's (an address or a role named twice anywhere is refused);
their other lines are exported as wii_entry_extra_profile, a second text, so the first profile's readers (which
refuse a role they don't know) never see them. runtime/shadow_player.c reads it.
"""
import os
import re
from pathlib import Path

_HOOK = re.compile(r"^hook\s+([0-9A-Fa-f]{8})\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
_SKIP = re.compile(r"^skip\s+([0-9A-Fa-f]{8})\s+([A-Za-z_][A-Za-z0-9_]*)(?:\s+(0[xX][0-9A-Fa-f]{1,8}|0|[1-9][0-9]{0,9}))?\s*$")


def profile_path(argv):
    if "--entry-hooks" in argv:
        at = argv.index("--entry-hooks") + 1
        if at >= len(argv):
            raise SystemExit("entry hooks: --entry-hooks needs a profile file")
        return argv[at]
    return os.environ.get("WII_SWHD_ENTRY_HOOKS", "") or None


def extra_paths(argv):
    """The extra profiles' files (--entry-hooks-extra A,B or WII_SWHD_ENTRY_HOOKS_EXTRA), in order; [] for none."""
    if "--entry-hooks-extra" in argv:
        at = argv.index("--entry-hooks-extra") + 1
        if at >= len(argv):
            raise SystemExit("entry hooks: --entry-hooks-extra needs a profile file")
        text = argv[at]
    else:
        text = os.environ.get("WII_SWHD_ENTRY_HOOKS_EXTRA", "")
    return [part for part in text.split(",") if part]


def read_profile(text, skips=None):
    """-> (hooks [(address, role)], profile lines without comments or blanks). Refuses a bad hook or skip line.
    skips: a list that gets the `skip` lines' (address, role)."""
    hooks, lines, skipped = [], [], []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        kind = line.split()[0]
        if kind in ("hook", "skip"):
            m = (_HOOK if kind == "hook" else _SKIP).match(line)
            if not m:
                raise SystemExit("entry hooks: line %d: want `%s` (8 hex digits): %r"
                                 % (number, "hook ADDR ROLE" if kind == "hook" else "skip ADDR ROLE [R3]", raw))
            if kind == "skip" and m.group(3) and int(m.group(3), 0) > 0xFFFFFFFF:  # as the runtime reads it (strtoul base 0)
                raise SystemExit("entry hooks: line %d: R3 is not a 32-bit number: %r" % (number, raw))
            address = int(m.group(1), 16)
            if address & 3:
                raise SystemExit("entry hooks: line %d: %08X is not a function entry (not 4-aligned)" % (number, address))
            if any(a == address for a, _ in hooks + skipped):
                raise SystemExit("entry hooks: line %d: %08X named twice" % (number, address))
            if any(r == m.group(2) for _, r in hooks + skipped):
                raise SystemExit("entry hooks: line %d: role %s named twice" % (number, m.group(2)))
            (hooks if kind == "hook" else skipped).append((address, m.group(2)))
        lines.append(" ".join(line.split()))
    if skips is not None:
        skips.extend(skipped)
    return hooks, lines


def hook_text(text, address, skip=False):
    """The text with the hook (or the skip test) at the entry of s_ADDR; (text, count of bodies found)."""
    head = re.compile(r"^(void s_%08X\(Cpu\* (?:__restrict )?c\) \{\n)" % address, re.M)
    found = len(head.findall(text))
    if found:
        first = "    if (PPC_ENTRY_SKIP(c, 0x%08Xu)) return;\n" if skip else "    PPC_ENTRY_HOOK(c, 0x%08Xu);\n"
        text = head.sub(lambda m: m.group(1) + first % address, text)
    return text, found


def c_string(lines):
    return "".join('"%s\\n"\n' % line.replace("\\", "\\\\").replace('"', '\\"') for line in lines) or '""'


def apply(generated, profile_file, extra_files=()):
    generated = Path(generated)
    skips = []
    hooks, lines = read_profile(Path(profile_file).read_text(), skips)
    if not hooks and not skips:
        raise SystemExit("entry hooks: %s names no `hook ADDR ROLE` or `skip ADDR ROLE` line" % profile_file)
    extra_lines = []
    for extra in extra_files:  # (kirby3p) their hooks join the first profile's; their text is exported apart
        more_skips = []
        more_hooks, more_lines = read_profile(Path(extra).read_text(), more_skips)
        if not more_hooks and not more_skips:
            raise SystemExit("entry hooks: %s names no `hook ADDR ROLE` or `skip ADDR ROLE` line" % extra)
        for address, role in more_hooks + more_skips:
            if any(a == address for a, _ in hooks + skips):
                raise SystemExit("entry hooks: %s: %08X is named in another profile too" % (extra, address))
            if any(r == role for _, r in hooks + skips):
                raise SystemExit("entry hooks: %s: role %s is named in another profile too" % (extra, role))
            (hooks if (address, role) in more_hooks else skips).append((address, role))
        extra_lines += more_lines
    leaves = generated / "swhd_inline_leaves.h"
    leaf_text = leaves.read_text() if leaves.exists() else ""
    every = [(a, r, False) for a, r in hooks] + [(a, r, True) for a, r in skips]
    found = {a: 0 for a, _, _ in every}
    changed = {}
    for path in sorted(generated.glob("swhd_code_*.c")):
        text = path.read_text()
        new = text
        for address, role, skip in every:
            if re.search(r"\bs_%08X_rc\(" % address, text):  # WII_REGCC: direct callers enter the fast body
                raise SystemExit("entry hooks: s_%08X (%s) has a register-convention body (WII_REGCC=1): its direct callers "
                                 "would skip the hook; translate without WII_REGCC or keep this function out of it" % (address, role))
            new, n = hook_text(new, address, skip)
            found[address] += n
        if new != text:
            changed[path] = new
    for address, role, skip in every:
        if found[address] != 1:
            raise SystemExit("entry hooks: s_%08X (%s): %d bodies found, want 1" % (address, role, found[address]))
        if re.search(r"\bs_%08X\b" % address, leaf_text):
            raise SystemExit("entry hooks: s_%08X (%s) is inlined as a leaf: its copies would skip the hook" % (address, role))
        if re.search(r"PPC_ENTRY_(?:HOOK|SKIP)\(c, 0x%08Xu\)" % address,
                     "".join(p.read_text() for p in generated.glob("swhd_code_*.c"))):
            raise SystemExit("entry hooks: s_%08X (%s) is hooked already (applied twice?)" % (address, role))
    for path, text in changed.items():  # every check first: a refusal leaves the tree as it was
        path.write_text(text)
    glue = sorted(generated.glob("swhd_glue_*.c"))[-1]
    glue.write_text(glue.read_text() +
                    "/* (kirbygoto) entry hooks: entryhooks.py */\n"
                    "__attribute__((visibility(\"default\"))) void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);\n"
                    "__attribute__((visibility(\"default\"))) void (*volatile wii_entry_watch)(Cpu* c, uint32_t address);\n"
                    "__attribute__((visibility(\"default\"))) int (*volatile wii_entry_skip)(Cpu* c, uint32_t address);\n"
                    "__attribute__((visibility(\"default\"))) const char wii_entry_hook_profile[] =\n%s;\n" % c_string(lines) +
                    ("__attribute__((visibility(\"default\"))) const char wii_entry_extra_profile[] =\n%s;\n" % c_string(extra_lines)
                     if extra_files else ""))
    print("entry hooks: %s: %d (%s)%s" % (profile_file, len(hooks), ", ".join("%08X %s" % (a, r) for a, r in hooks),
                                          "; skips: %d (%s)" % (len(skips), ", ".join("%08X %s" % (a, r) for a, r in skips))
                                          if skips else ""))
    return hooks
