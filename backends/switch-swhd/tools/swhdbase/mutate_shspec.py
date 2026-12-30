# SPDX-License-Identifier: MPL-2.0
"""Mutation check of shspec.py: each mutant must make test_shspec.py fail.
    python3 -I tools/swhdbase/mutate_shspec.py"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "shspec.py")).read()
MUTANTS = [
    ("                align = 16\n", ""),
    ("off = (off + align - 1) // align * align", "off = off"),
    ("off += (16 * count) if count is not None else size", "off += size"),
    ("self.stride = 16 if count is not None else SIZES[typ][1]", "self.stride = SIZES[typ][1]"),
    ("return self.offset + (index or 0) * self.stride + 4 * comp", "return self.offset + (index or 0) * self.stride + comp"),
    ('"vec2": (8, 8, 2)', '"vec2": (4, 8, 2)'),
    ("dyn = idx is not None and not idx.strip().isdigit()", "dyn = False"),
    ("comps = [COMP.index(c) for c in m.group(3)] if m.group(3) else list(range(me.ncomp))",
     "comps = [COMP.index(c) for c in m.group(3)[:1]] if m.group(3) else list(range(me.ncomp))"),
    ("            started = line.startswith(\"void main()\")\n            continue", "            started = True"),
    ("            pure = not IMPURE.search(text) and", "            pure = True and"),
    ("not any(k in impure for k in regs) and", ""),
    ("                if pure:\n                    impure.discard(k)\n                else:\n                    impure.add(k)",
     "                if not pure:\n                    impure.add(k)"),
    ("                src_words[k] = set(ws)", "                pass"),
    ("            for k in regs:\n                ws |= src_words.get(k, set())", "            pass"),
    ('part = rhs.split("?")[0] if ("?" in rhs and not is_if) else rhs', "part = rhs"),
    ('cond = COND_LINE.match(st) or "?" in rhs', "cond = COND_LINE.match(st)"),
    ('    return "uintBitsToFloat(0x%08xu)" % value', '    return "%d.0" % value'),
    ('        return "int(0x%08xu)" % value', '        return "uintBitsToFloat(0x%08xu)" % value'),
    ("vals.append(literal(me, match[w]) if w in match else None)", "vals.append(literal(me, match[w]) if w in match and c == 0 else None)"),
    ('ctor = IVEC if me.typ in INT_TYPES else UVEC if me.typ in UINT_TYPES else VEC', "ctor = VEC"),
    ("            raise ValueError(\"match word %d:%d is not inside a declared uniform member\" % (slot, off))", "            pass"),
    ("if off % 4 or not 0 <= val <= 0xFFFFFFFF or slot < 0:", "if not 0 <= val <= 0xFFFFFFFF or slot < 0:"),
    ('            raise ValueError("vertex words are not specialised here: %s" % item)', "            item = item[3:]"),
    ('return ",".join("%d:%d=%08x" % (s, o, v) for (s, o), v in sorted(d.items()))',
     'return ",".join("%d:%d=%x" % (s, o, v) for (s, o), v in sorted(d.items()))'),
    ("    return v if v != ps else v ^ 1", "    return ps"),
    ('.encode() + text.encode(), digest_size=8)', '.encode(), digest_size=8)'),
    ('            if decl.strip() and not MEMBER.fullmatch(decl.strip() + ";"):', '            if False:'),
    ('        return re.compile(r"(?!x)x")', '        return re.compile(r"")'),
    ('    decl_end = max((m.end() for m in UBO_DECL.finditer(glsl)), default=0)', '    decl_end = 0'),
    ("                if exp == 0xFF or (exp == 0 and v & 0x7FFFFF):", "                if exp == 0xFF:"),
    ("                if exp == 0xFF or (exp == 0 and v & 0x7FFFFF):", "                if exp == 0 and v & 0x7FFFFF:"),
    ("me.typ not in INT_TYPES + UINT_TYPES:", "True:"),
    ("            if strict_floats:\n                raise ValueError(what)", "            if False:\n                raise ValueError(what)"),
    ("        if (ps, format_match(match)) in seen:", "        if False:"),
    ("    os.makedirs(out_dir, exist_ok=True)\n    bench, table = [], []", "    bench, table = [], []"),
    ('        if v["verdict"] == "EXACT" and v["ship"] == "1":', '        if v["verdict"] == "EXACT":'),
    ('        if stage != "ps":\n            continue', '        pass'),
    ("            if sl == slot and off // 4 < len(vals):", "            if off // 4 < len(vals):"),
    ("cur[3][(sl, off)] = int(vals[off // 4], 16)", "cur[3][(sl, off)] = int(vals[off // 16], 16)"),
    ("                        if (mt, n, srcs) in kept:", "                        if True:"),
    ("            if kinds_of[ps] is None:\n                skipped += 1\n                continue", "            if kinds_of[ps] is None:\n                continue"),
    ('        if v["verdict"] == "EXACT" and v["ship"] == "1":', '        if v["ship"] == "1":'),
    ('        if stage != sc.STAGE_FRAGMENT:', '        if False:'),
    ('        if vh not in recs or vh not in table or table[vh][0] != int(ps_s, 16):', '        if False:'),
    ('        f.write(head + body)', '        f.write(head + b"".join(r for r, _ in recs.values()))'),
    ('    if not {"ps", "tag", "verdict", "ship"} <= set(cols):', '    if False:'),
    ('"%016x\\t%s\\t%s%016x.dksh\\t%s" % (ps, tag, dksh_prefix, vh,', '"%016x\\t%s\\t%016x.dksh\\t%s" % (ps, tag, vh,'),
    ("        if miss:\n            missing.update(miss)\n            continue", "        if miss:\n            missing.update(miss)"),
    ('c[2] = data if c[2] is None else {w: v for w, v in c[2].items() if data.get(w) == v}', "c[2] = data"),
    ("kept = [c for c in out if c[1] >= min_records and len(c[2]) >= min_sources]", "kept = [c for c in out if c[1] >= min_records]"),
    ("kept = [c for c in out if c[1] >= min_records and len(c[2]) >= min_sources]", "kept = [c for c in out if len(c[2]) >= min_sources]"),
    ("out.sort(key=lambda x: (-x[1], format_match(x[0])))", "out.sort(key=lambda x: (x[1], format_match(x[0])))"),
    ('            mt.update(const)', '            pass'),
    ('    if os.path.isdir(out_dir) and any(f.endswith(".frag") for f in os.listdir(out_dir)):', '    if False:'),
    ('        if not match:\n', '        if False:\n'),
    ('        if k == 0:\n            raise ValueError("%016x %s: no read replaced" % (ps, tag))', '        if False:\n            pass'),
    ('            return 0 if n else 2', '            return 0'),
    ('            if len(f) != 4:', '            if len(f) < 3:'),
]


def main():
    killed = 0
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print("mutant %d: pattern not unique/found: %r" % (i, a))
            return 2
        d = tempfile.mkdtemp()
        try:
            open(os.path.join(d, "shspec.py"), "w").write(SRC.replace(a, b))
            shutil.copy(os.path.join(HERE, "test_shspec.py"), d)
            try:
                r = subprocess.run([sys.executable, "-I", os.path.join(d, "test_shspec.py")], capture_output=True, timeout=60)
                dead = r.returncode != 0
            except subprocess.TimeoutExpired:
                dead = True
            killed += dead
            print(("killed   " if dead else "SURVIVED ") + "%d: %r -> %r" % (i, a.strip()[:60], b.strip()[:60]))
        finally:
            shutil.rmtree(d)
    print("%d/%d killed" % (killed, len(MUTANTS)))
    return 0 if killed == len(MUTANTS) else 1


if __name__ == "__main__":
    sys.exit(main())
