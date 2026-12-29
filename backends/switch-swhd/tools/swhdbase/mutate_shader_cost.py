# SPDX-License-Identifier: LicenseRef-TBD-by-USER (licence TBD by USER)
"""Mutation check of shader_cost.py: each mutant must make test_shader_cost.py fail.
    python3 -I tools/swhdbase/mutate_shader_cost.py"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "shader_cost.py")).read()
MUTANTS = [
    ('(0xE0000000, 0xFF000000, "ipa")', '(0xE0000000, 0xFC000000, "ipa")'),
    ('(0xC0000000, 0xE0000000, "tex")', '(0xC0000000, 0xF0000000, "tex")'),
    ('(0x50800000, 0xFFF80000, "mufu")', '(0x50800000, 0xFFF80000, "fp32")'),
    ('(0x40000000, 0xF0000000, "int"),\n', ''),
    ('    per_thread = (g + 7) // 8 * 8\n', '    per_thread = g\n'),
    ('return min(64, 65536 // (per_thread * 32))', 'return 65536 // (per_thread * 32)'),
    ('start = ctl + entry + (SPH_SIZE if typ != 5 else 0)', 'start = ctl + entry + 0x80'),
    ('end = ctl + (cb_off if cb_sz else code)', 'end = ctl + code'),
    ('if i % 4 and w]', 'if i % 4]'),
    ('    while out and out[-1][1] in TAIL_WORDS:\n        out.pop()\n', ''),
    ('return t + 8 if t % 32 == 0 else t', 'return t'),
    ('    if off & 0x800000:\n        off -= 0x1000000\n', ''),
    ('return "never" if neg else "always"', 'return "always"'),
    # (not a mutant: g = _guard(w) for SSY/PBK/PCNT is equivalent, their guard bits are 0 = "maybe" and unused)
    ('if g == "always" and (w & 0x1F) == 0xF:\n                    nxt.append((t, stack))',
     'if g == "always":\n                    nxt.append((t, stack))'),
    # (not a mutant: dropping a predicated EXIT's fall-through is equivalent for the shortest way, exiting is cheaper)
    ('            if j < 0:\n                return None\n', '            if j < 0:\n                j = 0\n'),
    ('        elif op12 == OP_RET:\n            return None\n', ''),
    ('        if i >= n:\n            return None', '        if i >= n:\n            return 0, dict.fromkeys(CLASSES, 0)'),
    ('if h not in idx and (only is None or h in only):', 'if h not in idx:'),
    ('if h not in idx and (only is None or h in only):', 'if only is None or h in only:'),
    ('if stage not in (STAGE_VERTEX, STAGE_FRAGMENT) or i', 'if i'),
    ('"px": px if px >= 0 else None', '"px": px'),
    ('    if frames:\n        return frames\n', ''),
    ('tgt = g[1] if g[1] != "-" else g[2]', 'tgt = g[2]'),
    ('verts = d["n"] * max(1, d["inst"])', 'verts = d["n"]'),
    ('px = d["px"] if d["px"] is not None else d["w"] * d["h"] * px_guess', 'px = d["w"] * d["h"] * px_guess'),
    ('    return max(sm, 1.0 / 16.0) if pixel else sm', '    return max(sm, 1.0 / 16.0)'),
    ('    sfu = (c["mufu"] + c["ipa"] + c["conv"]) / 32.0\n    tex = c["tex"] / 8.0\n    sm =',
     '    sfu = (c["mufu"] + c["ipa"] + c["conv"]) / 128.0\n    tex = c["tex"] / 8.0\n    sm ='),
    ('    sm = max(issue, sfu, tex) / 2.0\n    return max(sm', '    sm = max(issue, sfu, tex)\n    return max(sm'),
    ('if h in take and h not in swapped and take[h][0] == stage:', 'if h in take and take[h][0] == stage:'),
    ('                struct.pack_into("<I", head, WDK1_RECORD_HEADER - 4, len(dk))\n', ''),
    ('        out += base[end:]\n', ''),
    # (not a mutant: dropping 'and dk' is equivalent, the stage check refuses an empty DKSH too)
    ('        if swapped != want:', '        if False:'),
    ('return None if p is None else [w for _, w in p[3]]', 'return None if p is None else [w for _, w in p[3]][1:]'),
    ('        same = a == b\n', '        same = len(a) == len(b)\n'),
    ('                if h in stages and os.path.exists(f):', '                if os.path.exists(f):'),
    ('"gt": gt if gt >= 0 else None})', '"gt": gt})'),
    ('            if pixel and d.get("gt") is not None:', '            if d.get("gt") is not None:'),
    ('GPU_TICK_NS = 625.0 / 384.0', 'GPU_TICK_NS = 1.0'),
    ('best = {(0, ()): 0}', 'best = {}'),
    ('elif op12 in (OP_EXIT, OP_KIL):', 'elif op12 == OP_EXIT:'),
    # (not a mutant: an EXIT/KIL's fall-through never shortens the way, exiting is cheaper)
    ('str(st["min_insns"]) if st["min_ok"] else "?"', 'str(st["min_insns"])'),
    ('            if p is None or p[0] != want_type.get(stage):', '            if p is None:'),
    ('            if p is None or p[0] != want_type.get(stage):', '            if p is not None and p[0] != want_type.get(stage):'),
    ('        if f in bad:', '        if False:'),
    ('if m and (int(m.group(2)) or int(m.group(3))):', 'if m and int(m.group(3)):'),
    ('f = o.frame if o.frame is not None else max((k for k in frames if k not in bad), key=lambda k: len(frames[k]),', 'f = o.frame if o.frame is not None else min((k for k in frames if k not in bad),'),
]


def main():
    killed = 0
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print("mutant %d: pattern not unique/found: %r" % (i, a))
            return 2
        d = tempfile.mkdtemp()
        try:
            open(os.path.join(d, "shader_cost.py"), "w").write(SRC.replace(a, b))
            shutil.copy(os.path.join(HERE, "test_shader_cost.py"), d)
            try:
                r = subprocess.run([sys.executable, "-I", os.path.join(d, "test_shader_cost.py")], capture_output=True,
                                   timeout=60)
                dead = r.returncode != 0
            except subprocess.TimeoutExpired:  # a hang (e.g. a cycle in the shortest-way search) counts as caught
                dead = True
            killed += dead
            print(("killed   " if dead else "SURVIVED ") + "%d: %r -> %r" % (i, a.strip()[:60], b.strip()[:60]))
        finally:
            shutil.rmtree(d)
    print("%d/%d killed" % (killed, len(MUTANTS)))
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
