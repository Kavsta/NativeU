# This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
# distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Entry hooks (kirbygoto, 2026-12-30): a call into the runtime at the entry of a few named guest functions.

Translation word: --entry-hooks FILE (or WII_SWHD_ENTRY_HOOKS=FILE), default off. Off, nothing in the generated text
changes. FILE is a title's profile (configs/<title>/goto.txt): lines `hook ADDR ROLE` name the guest functions; every
other line is the profile's own (the runtime reads them, platform/switch/src/nx_goto_logic.c). Addresses only, no
game code.

On, after every other pass (swhd_wii.py main):
  - each named function's body (swhd_code_*.c, `void s_ADDR(Cpu* ...) {`) gets `PPC_ENTRY_HOOK(c, 0xADDRu);` as its
    first line: before the interrupt check and before the arguments are read into locals, so a hook that changes
    c->r[3..] changes what the function sees. A function not found exactly once, or one the translator inlines as a
    leaf (swhd_inline_leaves.h: its inlined copies would skip the hook), stops the translation;
  - the last glue part defines the hook pointer (runtime/swhd/swhd_ppc.h: wii_entry_hook, 0 until the runtime sets
    it) and wii_entry_hook_profile, the profile's text without comments, for the runtime to read.
Cost when the pointer is 0: one load and a branch at each hooked entry (functions called once per scene).
"""
import os
import re
from pathlib import Path

_HOOK = re.compile(r"^hook\s+([0-9A-Fa-f]{8})\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")


def profile_path(argv):
    if "--entry-hooks" in argv:
        at = argv.index("--entry-hooks") + 1
        if at >= len(argv):
            raise SystemExit("entry hooks: --entry-hooks needs a profile file")
        return argv[at]
    return os.environ.get("WII_SWHD_ENTRY_HOOKS", "") or None


def read_profile(text):
    """-> (hooks [(address, role)], profile lines without comments or blanks). Refuses a bad hook line."""
    hooks, lines = [], []
    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if line.split()[0] == "hook":
            m = _HOOK.match(line)
            if not m:
                raise SystemExit("entry hooks: line %d: want `hook ADDR ROLE` (8 hex digits): %r" % (number, raw))
            address = int(m.group(1), 16)
            if address & 3:
                raise SystemExit("entry hooks: line %d: %08X is not a function entry (not 4-aligned)" % (number, address))
            if any(a == address for a, _ in hooks):
                raise SystemExit("entry hooks: line %d: %08X named twice" % (number, address))
            if any(r == m.group(2) for _, r in hooks):
                raise SystemExit("entry hooks: line %d: role %s named twice" % (number, m.group(2)))
            hooks.append((address, m.group(2)))
        lines.append(" ".join(line.split()))
    return hooks, lines


def hook_text(text, address):
    """The text with the hook at the entry of s_ADDR; (text, count of bodies found)."""
    head = re.compile(r"^(void s_%08X\(Cpu\* (?:__restrict )?c\) \{\n)" % address, re.M)
    found = len(head.findall(text))
    if found:
        text = head.sub(lambda m: m.group(1) + "    PPC_ENTRY_HOOK(c, 0x%08Xu);\n" % address, text)
    return text, found


def c_string(lines):
    return "".join('"%s\\n"\n' % line.replace("\\", "\\\\").replace('"', '\\"') for line in lines) or '""'


def apply(generated, profile_file):
    generated = Path(generated)
    hooks, lines = read_profile(Path(profile_file).read_text())
    if not hooks:
        raise SystemExit("entry hooks: %s names no `hook ADDR ROLE` line" % profile_file)
    leaves = generated / "swhd_inline_leaves.h"
    leaf_text = leaves.read_text() if leaves.exists() else ""
    found = {a: 0 for a, _ in hooks}
    changed = {}
    for path in sorted(generated.glob("swhd_code_*.c")):
        text = path.read_text()
        new = text
        for address, role in hooks:
            if re.search(r"\bs_%08X_rc\(" % address, text):  # WII_REGCC: direct callers enter the fast body
                raise SystemExit("entry hooks: s_%08X (%s) has a register-convention body (WII_REGCC=1): its direct callers "
                                 "would skip the hook; translate without WII_REGCC or keep this function out of it" % (address, role))
            new, n = hook_text(new, address)
            found[address] += n
        if new != text:
            changed[path] = new
    for address, role in hooks:
        if found[address] != 1:
            raise SystemExit("entry hooks: s_%08X (%s): %d bodies found, want 1" % (address, role, found[address]))
        if re.search(r"\bs_%08X\b" % address, leaf_text):
            raise SystemExit("entry hooks: s_%08X (%s) is inlined as a leaf: its copies would skip the hook" % (address, role))
        if "PPC_ENTRY_HOOK(c, 0x%08Xu);" % address in "".join(p.read_text() for p in generated.glob("swhd_code_*.c")):
            raise SystemExit("entry hooks: s_%08X (%s) is hooked already (applied twice?)" % (address, role))
    for path, text in changed.items():  # every check first: a refusal leaves the tree as it was
        path.write_text(text)
    glue = sorted(generated.glob("swhd_glue_*.c"))[-1]
    glue.write_text(glue.read_text() +
                    "/* (kirbygoto) entry hooks: entryhooks.py */\n"
                    "void (*volatile wii_entry_hook)(Cpu* c, uint32_t address);\n"
                    "__attribute__((visibility(\"default\"))) const char wii_entry_hook_profile[] =\n%s;\n" % c_string(lines))
    print("entry hooks: %s: %d (%s)" % (profile_file, len(hooks),
                                        ", ".join("%08X %s" % (a, r) for a, r in hooks)))
    return hooks
