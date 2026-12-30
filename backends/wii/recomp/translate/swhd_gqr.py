# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""GQR0 as plain floats for swhd_wii.py (translation word WII_SWHD_GQR_STATIC=1).

The compilers that built the games keep GQR0 at 0 (floats, no scaling) and use it for every matrix, vector and saved
register, but a program may set it, and a context brings its own, so each access tested it. transform() gives a function
with such accesses two bodies over the same locals: the first has no test, the second is the function as it was. GQR0
is looked at once on entry, and again wherever it can have changed: after anything that may run other code (a call, a
hook, a trap, a poll at a loop turn) and after the function's own mtspr. When it isn't plain floats there, the function
goes on in its second body, at the same instruction, and stays in it until it returns. What is read is the register
itself, so nothing has to be told when a context is loaded. A look no access can follow before the next one is left
out, and a function whose looks would save fewer than SAVES tests stays as it is. GQR1 to GQR7 keep their test in both
bodies."""
import re

SAVES = 2
_STATEMENT = re.compile(r"^    (.*) (/\* ([0-9A-F]{8}): [0-9A-F]{8} \*/)$")
_LABEL = re.compile(r"^L_([0-9A-F]{8}): ;$")
_ACCESS = re.compile(r"\bpsq_(load|store)(_l)?\(c, ([^;]*?), 0\);")
_TAIL = re.compile(r"MUSTTAIL return [^;]*;")
_USES_CPU = re.compile(r"\b(\w+)\(c\b")
_WRITES_GQR0 = re.compile(r"c->gqr\[0\]\s*(?:=(?!=)|\|=|&=)")
_GOTO = re.compile(r"\bgoto L_([0-9A-F]{8});")
_LOOP = "PPC_LOOP(); "
_LOOP_GOTO = re.compile(r"PPC_LOOP\(\); goto L_([0-9A-F]{8});")
# helpers that take the Cpu and run nothing else (as SWHD's calleeregs.py counts them)
_QUIET = {"cr_set_s", "cr_set_u", "cr_set_f", "cr_set_s_m", "cr_set_u_m", "cr_set_f_m", "cr0_rc", "cr0_rc_m", "psq_load",
          "psq_store", "psq_load_l", "psq_store_l", "ppc_mfcr", "ppc_mtcrf", "ppc_fctiw", "ppc_lwarx", "ppc_stwcx",
          "ppc_mfxer", "ppc_mtxer", "PPC_SET_LR", "PPC_KEEP_R", "PPC_KEEP_F"}


def may_change_gqr0(statement):
    """Whether GQR0 may be another after the statement (tail calls leave the function: they don't count)."""
    s = _TAIL.sub("", statement)
    return bool(_WRITES_GQR0.search(s)) or any(m.group(1) not in _QUIET for m in _USES_CPU.finditer(s))


def accesses(text):
    """The psq accesses through GQR0 in a function's text."""
    return len(_ACCESS.findall(text))


def reaches_access(statements):
    """[(address, statement)] in order -> the addresses an access through GQR0 can follow, the statement itself
    included, with nothing in between that may change GQR0."""
    index = {a: i for i, (a, _) in enumerate(statements)}
    n = len(statements)
    access = [bool(_ACCESS.search(s)) for _, s in statements]
    changes = [may_change_gqr0(s) for _, s in statements]
    follows = [([i + 1] if i + 1 < n else []) + [index[t] for t in _GOTO.findall(s) if t in index]
               for i, (_, s) in enumerate(statements)]  # (falling through even past a jump: only more looks)
    live = [False] * n
    again = True
    while again:
        again = False
        for i in range(n - 1, -1, -1):
            if not live[i] and (access[i] or (not changes[i] and any(live[j] for j in follows[i]))):
                live[i] = again = True
    return {a for (a, _), on in zip(statements, live) if on}


def _without_test(m):
    kind, local, rest = m.groups()
    return "psq_%s_plain(%s);" % (kind, rest) if local else "psq_%s_plain_c(c, %s);" % (kind, rest)


def transform(text, ret="return;"):
    """The function with its two bodies, or the text as it is (no access through GQR0, or a shape not known here).
    ret: the first body's return when it falls to its end (kirbyregcc: a fast body returns its pair)."""
    if not accesses(text):
        return text
    lines = text.split("\n")
    first = next((i for i, l in enumerate(lines) if _LABEL.match(l) or _STATEMENT.match(l)), None)
    last = next((i for i in range(len(lines) - 1, -1, -1) if _STATEMENT.match(lines[i])), None)
    if first is None or last is None or lines[-1] != "}":
        return text
    if any(line == "}" for line in lines[:-1]):
        return text  # more than one function (a native row's wrapper beside the game's code): left as it is
    body = lines[first:last + 1]
    parsed = []
    for line in body:
        label, statement = _LABEL.match(line), _STATEMENT.match(line)
        if not label and not statement:
            return text
        parsed.append((label.group(1), None, None) if label else (statement.group(3), statement.group(1), statement.group(2)))
    addresses = [a for a, s, _ in parsed if s is not None]
    after = dict(zip(addresses, addresses[1:] + [None]))
    needed = reaches_access([(a, s) for a, s, _ in parsed if s is not None])
    fast, resumed, polled, looks = [], set(), set(), int(addresses[0] in needed)
    for address, statement, comment in parsed:
        if statement is None:
            fast.append("L_%s: ;" % address)
            continue
        s = _ACCESS.sub(_without_test, statement)
        # A switch that closes a loop: its poll has run, and the second body goes on after its own.
        if s.startswith(_LOOP + "switch (") and any(t in needed for t in _GOTO.findall(s)):
            polled.add(address)
            s = "PPC_LOOP_GQR0(goto P_%s); " % address + s[len(_LOOP):]
        s = _LOOP_GOTO.sub(lambda m: "PPC_LOOP_GQR0(goto G_%s); goto L_%s;" % (m.group(1), m.group(1))
                           if m.group(1) in needed else m.group(0), s)
        if "PPC_LOOP()" in _LOOP_GOTO.sub("", s) and any(t in needed for t in _GOTO.findall(s)):
            return text
        if may_change_gqr0(statement):
            ahead = {t for t in _GOTO.findall(statement)} | {after[address]}
            if _ACCESS.search(statement) or (ahead & needed and _GOTO.search(statement)):
                return text  # (a statement that also jumps or converts: not a form SWHD writes)
            if after[address] in needed:
                resumed.add(after[address])
                looks += 1
                s += " PPC_CHECK_GQR0(G_%s);" % after[address]
        fast.append("    %s %s" % (s, comment))
    if accesses(text) - looks < SAVES:
        return text
    general, labelled = [], set()
    for address, statement, comment in parsed:
        if statement is None or (address in resumed and address not in labelled):
            general.append("G_%s: ;" % address)
            labelled.add(address)
        if statement is not None:
            if address in polled:
                statement = "%sP_%s: ; %s" % (_LOOP, address, statement[len(_LOOP):])
            general.append("    %s %s" % (re.sub(r"\bgoto L_", "goto G_", statement), comment))
    tail = lines[last + 1:-1]
    entry = ["    PPC_CHECK_GQR0(G_ENTRY);"] if addresses[0] in needed else []
    return "\n".join(lines[:first] + entry + fast + tail + ["    " + ret, "G_ENTRY: PPC_COLD_LABEL;"] + general + tail + ["}"])
