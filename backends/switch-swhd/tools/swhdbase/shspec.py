# SPDX-License-Identifier: MPL-2.0
"""(swhd-base yexpshspec) Per-state specialised pixel shaders, keyed by EXACT uniform words. Title-generic: no title's
hashes, values or shaders in here (per-title data lives in work/wiiu/<title>/shspec/, never in a repo).

Input GLSL is the glsl_to_deko form (`dksh_cache convert`, what uam compiles): its `layout(binding = N, std140)`
numbers ARE the deko3d UBO slots (glsl_convert.h renumbers from 0), so a word is named `<slot>:<byte offset>` exactly
as the bench's match form `ps:<slot>:<offset>=<hex32>` (offset in bytes inside the bound buffer, value = the
little-endian 32-bit word the GPU reads).

  words   <glsl>                       the statically indexed uniform words, each tagged ctl (reaches a predicate / if /
                                       discard / select condition) or data; dynamic indexing listed apart
  records <dump.txt> <glsl dir> <source> -o <records.tsv>   records.tsv rows from `shbench_verdict.py dump --words` of
                                       one capture (source = its level / route tag); only the pixel stage's words each
                                       shader reads statically (its glsl in <glsl dir>); shaders without glsl skipped
  model   <glsl> <records.tsv> [...]   state classes over the ctl words seen in captured records (one row per record:
                                       `ps<TAB>record<TAB>source<TAB>slot:off=hex,...`); --min-records N, --min-sources N,
                                       --key ctl (default) | const (also fold the words constant inside a class)
  spec    <glsl> <match> -o <out>      the GLSL with every read of a matched word replaced by its exact bit pattern
  split   <variants.wdk1> <out dir>    each compiled variant as <hash>.dksh (the bench reads variants.tsv's files)
  select  <variants.wdk1> <emit dir> <verdict.tsv> <out dir>   yexp-shspec.tsv + yexp-shspec.wdk1 with ONLY the
                                       (ps, tag) rows shbench_verdict.py calls EXACT (ship 1): the card's spec files
  emit    <glsl dir> <classes.tsv> <out dir>   one variant GLSL per class (named <variant hash>.frag) + variants.tsv
                                       (bench: ps, tag, dksh file, match) + shspec.tsv (runtime table)

Never a guess: a variant is only made for a value tuple seen in records, and the runtime uses it only when every
matched word equals the captured value at that draw (anything else draws the stock shader). Exactness is decided by
the bench on captured inputs (shbench_verdict.py), not here.
"""
import argparse
import hashlib
import os
import re
import sys

COMP = "xyzw"
UBO_DECL = re.compile(r"layout\(binding\s*=\s*(\d+)\s*,\s*std140\)\s*uniform\s+(\w+)\s*\{(.*?)\};", re.S)
MEMBER = re.compile(r"(?:uniform\s+)?(vec4|ivec4|uvec4|vec2|ivec2|float|int|uint)\s+(\w+)\s*(?:\[(\d+)\])?\s*;")
SIZES = {"vec4": (16, 16, 4), "ivec4": (16, 16, 4), "uvec4": (16, 16, 4), "vec2": (8, 8, 2), "ivec2": (8, 8, 2),
         "float": (4, 4, 1), "int": (4, 4, 1), "uint": (4, 4, 1)}  # (std140 align, size, components)
INT_TYPES = ("ivec4", "ivec2", "int")
UINT_TYPES = ("uvec4", "uint")


class Member:
    def __init__(self, slot, name, typ, count, offset):
        self.slot, self.name, self.typ, self.count, self.offset = slot, name, typ, count, offset
        self.ncomp = SIZES[typ][2]
        self.stride = 16 if count is not None else SIZES[typ][1]  # std140: array elements are vec4 aligned

    def word(self, index, comp):
        """byte offset of element `index` component `comp` inside the buffer"""
        return self.offset + (index or 0) * self.stride + 4 * comp


def members(glsl):
    """{member name: Member} of every std140 uniform block, with std140 offsets"""
    out = {}
    for m in UBO_DECL.finditer(glsl):
        slot, off = int(m.group(1)), 0
        body = m.group(3)
        for decl in body.split(";"):
            if decl.strip() and not MEMBER.fullmatch(decl.strip() + ";"):
                raise ValueError("uniform block %s: declaration not understood (offsets would shift): %r" %
                                 (m.group(2), decl.strip()))
        for mm in MEMBER.finditer(body):
            typ, name, cnt = mm.group(1), mm.group(2), mm.group(3)
            align, size, _ = SIZES[typ]
            count = int(cnt) if cnt is not None else None
            if count is not None:
                align = 16
            off = (off + align - 1) // align * align
            out[name] = Member(slot, name, typ, count, off)
            off += (16 * count) if count is not None else size
    return out


def ref_pattern(mem):
    if not mem:
        return re.compile(r"(?!x)x")  # matches nothing: a shader without uniform blocks
    names = "|".join(sorted((re.escape(n) for n in mem), key=len, reverse=True))
    # name, optional [index], optional swizzle (not followed by a further identifier character)
    return re.compile(r"\b(%s)\b(?:\[([^\[\]]*)\])?(?:\.([xyzw]{1,4})(?![\w]))?" % names)


def refs(line, mem, pat):
    """[(match, member, static index or None, dynamic(bool), comps)] for the uniform references on a line"""
    out = []
    for m in pat.finditer(line):
        me = mem[m.group(1)]
        idx = m.group(2)
        if me.count is not None and idx is None:
            continue  # the array as a whole: never in the decompiler's output; not touched
        dyn = idx is not None and not idx.strip().isdigit()
        comps = [COMP.index(c) for c in m.group(3)] if m.group(3) else list(range(me.ncomp))
        out.append((m, me, int(idx) if idx is not None and not dyn else None, dyn, comps))
    return out


REG = re.compile(r"\b(R\d+i|PV[01]i[xyzw]|PS[01]i|backupReg\di|tempi|tempResult[fi]|ARi|predResult)\b(?:\.([xyzw]{1,4}))?")
COND_LINE = re.compile(r"^\s*(predResult\s*=|if\s*\(|.*\bdiscard\b)")
# reads that make a value depend on the pixel: interpolants, the fragment position, texture fetches, derivatives
IMPURE = re.compile(r"\b(passParameter\w*|gl_FragCoord|GET_FRAGCOORD|gl_FrontFacing|gl_SampleID|texture\w*|texelFetch\w*|"
                    r"dFd[xy]\w*|fwidth\w*|imageLoad|textureGather\w*)\b")


def reg_keys(text):
    keys = set()
    for m in REG.finditer(text):
        base, sw = m.group(1), m.group(2)
        if sw:
            keys.update(base + "." + c for c in sw)
        elif re.match(r"^(R\d+i|tempi|ARi)$", base):
            keys.update(base + "." + c for c in COMP)
        else:
            keys.add(base)
    return keys


def words(glsl):
    """({(slot, off): 'ctl'|'data'}, [dynamic refs as text]) for the shader's uniform reads. ctl = the word feeds a
    branch / discard / select condition that ONLY uniforms and constants decide (no interpolant, fragment position or
    texture behind it): fixing such a word removes a branch. Purity is a forward pass in text order where the latest
    write of a register decides (a heuristic across the decompiler's predicated blocks: it only chooses what to key).
    The keying choice never affects correctness: a variant folds exactly the words it is keyed
    on and the runtime checks every one of them."""
    mem = members(glsl)
    pat = ref_pattern(mem)
    impure, src_words = set(), {}
    kinds, dyn = {}, []
    started = False
    for line in glsl.splitlines():
        if not started:
            started = line.startswith("void main()")
            continue
        rs = refs(line, mem, pat)
        here = set()
        for m, me, idx, d, comps in rs:
            if d:
                dyn.append(m.group(0))
                continue
            for c in comps:
                w = (me.slot, me.word(idx, c))
                here.add(w)
                kinds.setdefault(w, "data")
        st = line.strip()
        is_if = st.startswith("if")
        if not is_if and not re.match(r"^[\w\[\]\.]+\s*=[^=]", st):
            continue
        lhs, rhs = ("", st) if is_if else (st.split("=", 1)[0], st.split("=", 1)[1])
        cond = COND_LINE.match(st) or "?" in rhs
        part = rhs.split("?")[0] if ("?" in rhs and not is_if) else rhs
        for text, is_cond in ((part, True), (rhs, False)):
            regs = reg_keys(text)
            pure = not IMPURE.search(text) and not any(k in impure for k in regs) and not any(
                d for _, _, _, d, _ in refs(text, mem, pat))
            ws = {(me.slot, me.word(idx, c)) for m, me, idx, d, comps in refs(text, mem, pat) if not d for c in comps}
            for k in regs:
                ws |= src_words.get(k, set())
            if is_cond:
                if cond and pure:
                    for w in ws:
                        kinds[w] = "ctl"
                continue
            for k in reg_keys(lhs):  # the latest write in text order decides (keying heuristic only)
                if pure:
                    impure.discard(k)
                else:
                    impure.add(k)
                src_words[k] = set(ws)
    return kinds, dyn


def literal(member, value):
    if member.typ in INT_TYPES:
        return "int(0x%08xu)" % value
    if member.typ in UINT_TYPES:
        return "0x%08xu" % value
    return "uintBitsToFloat(0x%08xu)" % value


VEC = {2: "vec2", 3: "vec3", 4: "vec4"}
IVEC = {2: "ivec2", 3: "ivec3", 4: "ivec4"}
UVEC = {2: "uvec2", 3: "uvec3", 4: "uvec4"}


def parse_match(s):
    """'slot:off=hex,...' (an optional 'ps:' prefix per item) -> {(slot, off): value}"""
    out = {}
    if not s:
        return out
    for item in s.split(","):
        item = item.strip()
        if item.startswith("ps:"):
            item = item[3:]
        if item.startswith("vs:"):
            raise ValueError("vertex words are not specialised here: %s" % item)
        k, v = item.split("=")
        slot, off = k.split(":")
        slot, off, val = int(slot), int(off), int(v, 16)
        if off % 4 or not 0 <= val <= 0xFFFFFFFF or slot < 0:
            raise ValueError("bad match item %s" % item)
        out[(slot, off)] = val
    return out


def format_match(d):
    return ",".join("%d:%d=%08x" % (s, o, v) for (s, o), v in sorted(d.items()))


def spec(glsl, match):
    """(the GLSL with EVERY read of a matched word replaced by its exact bit pattern, number of component reads
    replaced). The runtime checks every matched word before it draws the variant, so all of them may be folded."""
    mem = members(glsl)
    pat = ref_pattern(mem)
    for (slot, off) in match:
        if not any(me.slot == slot and me.offset <= off < me.offset + (16 * me.count if me.count is not None else
                   SIZES[me.typ][1]) for me in mem.values()):
            raise ValueError("match word %d:%d is not inside a declared uniform member" % (slot, off))
    decl_end = max((m.end() for m in UBO_DECL.finditer(glsl)), default=0)  # declarations are never rewritten
    out, n = [glsl[:decl_end]], 0
    for line in glsl[decl_end:].split("\n"):
        rs = refs(line, mem, pat)
        if not rs:
            out.append(line)
            continue
        pieces, last = [], 0
        for m, me, idx, d, comps in rs:
            if d:
                continue
            vals = []
            for c in comps:
                w = (me.slot, me.word(idx, c))
                vals.append(literal(me, match[w]) if w in match else None)
            if not any(v is not None for v in vals):
                continue
            base = m.group(1) + ("[%d]" % idx if idx is not None else "")
            parts = [v if v is not None else "%s.%s" % (base, COMP[c]) if me.ncomp > 1 else base
                     for v, c in zip(vals, comps)]
            if len(parts) == 1:
                text = "(" + parts[0] + ")"
            else:
                ctor = IVEC if me.typ in INT_TYPES else UVEC if me.typ in UINT_TYPES else VEC
                text = "%s(%s)" % (ctor[len(parts)], ", ".join(parts))
            n += sum(v is not None for v in vals)
            pieces.append(line[last:m.start()] + text)
            last = m.end()
        pieces.append(line[last:])
        out.append("".join(pieces))
    return out[0] + "\n".join(out[1:]), n


def odd_floats(glsl, match):
    """matched words read as a float member whose bits are NaN, Inf or a denormal (uam may fold such a literal
    differently from run-time math; the bench decides, this only lists them)"""
    out = []
    for (slot, off), v in sorted(match.items()):
        for me in members(glsl).values():
            size = 16 * me.count if me.count is not None else SIZES[me.typ][1]
            if me.slot == slot and me.offset <= off < me.offset + size and me.typ not in INT_TYPES + UINT_TYPES:
                exp = (v >> 23) & 0xFF
                if exp == 0xFF or (exp == 0 and v & 0x7FFFFF):
                    out.append((slot, off))
    return out


def variant_hash(ps, match, text=""):
    """64-bit name of a variant (its stock hash, match and emitted text: a stale DKSH of other text gets another
    name): never equal to its stock hash; stable across runs"""
    h = hashlib.blake2b(("shspec1:%016x:%s:" % (ps, format_match(match))).encode() + text.encode(), digest_size=8).digest()
    v = int.from_bytes(h, "little")
    return v if v != ps else v ^ 1


def read_records(paths):
    """[(ps, record, source, {word: value})] from record TSVs"""
    rows = []
    for p in paths:
        for ln in open(p):
            ln = ln.rstrip("\n")
            if not ln or ln.startswith("#") or ln.startswith("ps\t"):
                continue
            f = ln.split("\t")
            if len(f) != 4:
                raise ValueError("%s: want 4 columns: %r" % (p, ln))
            rows.append((int(f[0], 16), f[1], f[2], parse_match(f[3])))
    return rows


def records_from_dump(lines, glsl_dir, source):
    """[(ps, record, source, {word: value})] from the dump --words text; (rows, skipped records)"""
    rows, skipped, cur, kinds_of = [], 0, None, {}

    def flush():
        if cur is not None:
            rows.append(cur)

    for ln in lines:
        if ln.startswith("#") or ln.startswith("rec\t") or not ln.strip():
            continue
        if not ln.startswith("  "):
            flush()
            cur = None
            f = ln.split("\t")
            if len(f) < 8:
                raise ValueError("dump: not a record line: %r" % ln)
            ps = int(f[2], 16)
            if ps not in kinds_of:
                path = os.path.join(glsl_dir, "%016x.frag" % ps)
                kinds_of[ps] = words(read(path))[0] if os.path.exists(path) else None
            if kinds_of[ps] is None:
                skipped += 1
                continue
            cur = (ps, "%s:%s" % (source, f[0]), source, {})
            continue
        if cur is None:
            continue
        head, _, rest = ln.strip().partition(" ")
        stage, slot = head.split(":")
        if stage != "ps":
            continue
        slot = int(slot)
        vals = rest.split()
        for (sl, off) in kinds_of[cur[0]]:
            if sl == slot and off // 4 < len(vals):
                cur[3][(sl, off)] = int(vals[off // 4], 16)
    flush()
    return rows, skipped


def model(glsl, ps, rows, min_records=1, min_sources=1, key="ctl"):
    """state classes of one shader: [(match, records, sources)] sorted by records, the classes kept (>= min_records and
    >= min_sources distinct sources), and the ctl words some record lacked (those records are not classed). A class is
    one tuple of the ctl words' values; key const adds every other word the shader reads statically whose value is
    the same in all of the class's records (more folding, a stricter match)."""
    if key not in ("ctl", "const"):
        raise ValueError("key must be ctl or const")
    kinds, _ = words(glsl)
    ctl = sorted(w for w, k in kinds.items() if k == "ctl")
    classes, missing = {}, set()
    for p, rec, src, vals in rows:
        if p != ps:
            continue
        miss = [w for w in ctl if w not in vals]
        if miss:
            missing.update(miss)
            continue
        k = tuple((w, vals[w]) for w in ctl)
        c = classes.setdefault(k, [0, set(), None])
        c[0] += 1
        c[1].add(src)
        if key == "const":
            data = {w: vals[w] for w, kd in kinds.items() if kd == "data" and w in vals}
            c[2] = data if c[2] is None else {w: v for w, v in c[2].items() if data.get(w) == v}
    out = []
    for k, (n, srcs, const) in classes.items():
        mt = dict(k)
        if const:
            mt.update(const)
        out.append((mt, n, sorted(srcs)))
    out.sort(key=lambda x: (-x[1], format_match(x[0])))
    kept = [c for c in out if c[1] >= min_records and len(c[2]) >= min_sources]
    return out, kept, sorted(missing)


def emit(glsl_dir, classes_tsv, out_dir, strict_floats=False, dksh_prefix=""):
    """classes.tsv rows `ps<TAB>tag<TAB>match` -> <out>/<variant>.frag, variants.tsv (bench), shspec.tsv (runtime).
    Every row is checked before anything is written. Returns (variants, notes)."""
    if os.path.isdir(out_dir) and any(f.endswith(".frag") for f in os.listdir(out_dir)):
        raise ValueError("%s holds variants of an earlier run: give an empty folder" % out_dir)
    rows, seen, notes = [], set(), []
    for ln in open(classes_tsv):
        ln = ln.rstrip("\n")
        if not ln or ln.startswith("#") or ln.startswith("ps\t"):
            continue
        f = ln.split("\t")
        if len(f) != 3:
            raise ValueError("classes row: want ps, tag, match: %r" % ln)
        ps_s, tag, m = f
        ps, match = int(ps_s, 16), parse_match(m)
        if not match:
            raise ValueError("%s: empty match (a variant for every state is not a specialisation)" % tag)
        if (ps, format_match(match)) in seen:
            raise ValueError("%016x %s: the same match twice" % (ps, tag))
        seen.add((ps, format_match(match)))
        src = read(os.path.join(glsl_dir, "%016x.frag" % ps))
        text, k = spec(src, match)
        if k == 0:
            raise ValueError("%016x %s: no read replaced" % (ps, tag))
        odd = odd_floats(src, match)
        if odd:
            what = "%016x %s: NaN/Inf/denormal float literal(s) at %s" % (ps, tag, " ".join("%d:%d" % w for w in odd))
            if strict_floats:
                raise ValueError(what)
            notes.append(what)
        rows.append((ps, tag, match, text, variant_hash(ps, match, text)))
    os.makedirs(out_dir, exist_ok=True)
    bench, table = [], []
    for ps, tag, match, text, vh in rows:
        with open(os.path.join(out_dir, "%016x.frag" % vh), "w", newline="") as f:
            f.write(text)
        bench.append("%016x\t%s\t%s%016x.dksh\t%s" % (ps, tag, dksh_prefix, vh, ",".join("ps:" + x for x in format_match(match).split(","))))
        table.append("%016x\t%016x\t%s" % (ps, vh, format_match(match)))
    with open(os.path.join(out_dir, "variants.tsv"), "w") as f:
        f.write("\n".join(bench) + "\n")
    with open(os.path.join(out_dir, "shspec.tsv"), "w") as f:
        f.write("# shspec1 ps\tvariant\tmatch(slot:byteoff=hex32)\n" + "\n".join(table) + "\n")
    return len(rows), notes


def wdk1_records(path):
    """(the 16-byte header, {hash: (raw record bytes, DKSH)}) of a compile-dir WDK1 file"""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import shader_cost as sc
    data = open(path, "rb").read()
    _, recs, end = sc.read_wdk1(data)
    out = {}
    for i, (off, stage, h, body) in enumerate(recs):
        nxt = recs[i + 1][0] if i + 1 < len(recs) else end
        if stage != sc.STAGE_FRAGMENT:
            raise ValueError("%s: record %016x is not a pixel shader" % (path, h))
        if h in out:
            raise ValueError("%s: %016x twice" % (path, h))
        out[h] = (data[off:nxt], body)
    return data[:sc.WDK1_HEADER], out


def split(wdk1, out_dir):
    _, recs = wdk1_records(wdk1)
    os.makedirs(out_dir, exist_ok=True)
    for h, (_, body) in recs.items():
        with open(os.path.join(out_dir, "%016x.dksh" % h), "wb") as f:
            f.write(body)
    return len(recs)


def select(wdk1, emit_dir, verdict_tsv, out_dir):
    """the card's spec files from the EXACT (ship 1) verdicts only; returns (kept, dropped)"""
    head, recs = wdk1_records(wdk1)
    lines = open(verdict_tsv).read().splitlines()
    cols = lines[0].split("\t") if lines else []
    if not {"ps", "tag", "verdict", "ship"} <= set(cols):
        raise ValueError("%s: not a shbench_verdict.py verdict file" % verdict_tsv)
    ok = set()
    for ln in lines[1:]:
        v = dict(zip(cols, ln.split("\t")))
        if v["verdict"] == "EXACT" and v["ship"] == "1":
            ok.add((int(v["ps"], 16), v["tag"]))
    table = {}
    for ln in open(os.path.join(emit_dir, "shspec.tsv")):
        if ln.startswith("#") or not ln.strip():
            continue
        ps, vh, m = ln.rstrip("\n").split("\t")
        table[int(vh, 16)] = (int(ps, 16), m)
    rows, body, dropped = [], b"", 0
    for ln in open(os.path.join(emit_dir, "variants.tsv")):
        if not ln.strip():
            continue
        ps_s, tag, f, _ = ln.rstrip("\n").split("\t")
        vh = int(os.path.basename(f).split(".")[0], 16)
        if (int(ps_s, 16), tag) not in ok:
            dropped += 1
            continue
        if vh not in recs or vh not in table or table[vh][0] != int(ps_s, 16):
            raise ValueError("%s %s: variant %016x missing from the WDK1 or the table" % (ps_s, tag, vh))
        rows.append("%s\t%016x\t%s" % (ps_s, vh, table[vh][1]))
        body += recs[vh][0]
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, "yexp-shspec.wdk1"), "wb") as f:
        f.write(head + body)
    with open(os.path.join(out_dir, "yexp-shspec.tsv"), "w") as f:
        f.write("# shspec1 EXACT only (%s)\n" % os.path.basename(verdict_tsv) + "".join(r + "\n" for r in rows))
    return len(rows), dropped


def ufblock_slot(glsl):
    for m in UBO_DECL.finditer(glsl):
        if m.group(2) == "ufBlock":
            return int(m.group(1))
    return -1


def read(path):
    with open(path, newline="") as f:
        return f.read()


def main(argv):
    ap = argparse.ArgumentParser(prog="shspec.py")
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("words"); w.add_argument("glsl")
    rc_ = sub.add_parser("records"); rc_.add_argument("dump"); rc_.add_argument("glsl_dir"); rc_.add_argument("source")
    rc_.add_argument("-o", required=True)
    m = sub.add_parser("model"); m.add_argument("glsl"); m.add_argument("records", nargs="+")
    m.add_argument("--min-records", type=int, default=1); m.add_argument("--min-sources", type=int, default=1)
    m.add_argument("--ps", help="the shader's hash (default: the file name)"); m.add_argument("--key", default="ctl")
    m.add_argument("--classes", help="append the kept classes to this file as emit rows (ps, tag, match)")
    s = sub.add_parser("spec"); s.add_argument("glsl"); s.add_argument("match"); s.add_argument("-o", required=True)
    sp_ = sub.add_parser("split"); sp_.add_argument("wdk1"); sp_.add_argument("out_dir")
    se = sub.add_parser("select"); se.add_argument("wdk1"); se.add_argument("emit_dir"); se.add_argument("verdict")
    se.add_argument("out_dir")
    e = sub.add_parser("emit"); e.add_argument("glsl_dir"); e.add_argument("classes"); e.add_argument("out_dir")
    e.add_argument("--strict-floats", action="store_true", help="refuse NaN/Inf/denormal float literals")
    e.add_argument("--dksh-prefix", default="", help="path before <hash>.dksh in variants.tsv (the bench's sdmc folder)")
    o = ap.parse_args(argv)
    try:
        if o.cmd == "words":
            kinds, dyn = words(read(o.glsl))
            for (slot, off), k in sorted(kinds.items()):
                print("%d:%d\t%s" % (slot, off, k))
            print("# %d words, %d ctl, %d dynamic refs%s" % (len(kinds), sum(k == "ctl" for k in kinds.values()),
                                                              len(dyn), (": " + " ".join(sorted(set(dyn)))) if dyn else ""))
            return 0
        if o.cmd == "records":
            rows, skipped = records_from_dump(open(o.dump).read().splitlines(), o.glsl_dir, o.source)
            with open(o.o, "w") as f:
                f.write("ps\trecord\tsource\twords\n")
                for ps, rec, src, vals in rows:
                    f.write("%016x\t%s\t%s\t%s\n" % (ps, rec, src, format_match(vals)))
            print("records: %d rows, %d records of shaders without glsl skipped -> %s" % (len(rows), skipped, o.o))
            return 0
        if o.cmd == "model":
            ps = int(o.ps or os.path.basename(o.glsl).split(".")[0], 16)
            allc, kept, missing = model(read(o.glsl), ps, read_records(o.records), o.min_records, o.min_sources, o.key)
            for i, (mt, n, srcs) in enumerate(allc):
                print("%016x\ts%d\t%s\t# records %d sources %s%s" % (ps, i, format_match(mt), n, ",".join(srcs),
                      "" if (mt, n, srcs) in kept else " (below the floor: not emitted)"))
            if o.classes:
                with open(o.classes, "a") as f:
                    for i, (mt, n, srcs) in enumerate(allc):
                        if (mt, n, srcs) in kept and mt:   # no ctl word (e.g. a 23-instruction shader): nothing to fold
                            f.write("%016x\ts%d\t%s\n" % (ps, i, format_match(mt)))
            if missing:
                print("# ctl words absent from some records (those records cannot be classed): " +
                      " ".join("%d:%d" % w for w in missing))
            return 0
        if o.cmd == "spec":
            text, n = spec(read(o.glsl), parse_match(o.match))
            with open(o.o, "w", newline="") as f:
                f.write(text)
            print("spec: %d reads replaced -> %s" % (n, o.o))
            return 0 if n else 2
        if o.cmd == "split":
            print("split: %d variants -> %s" % (split(o.wdk1, o.out_dir), o.out_dir))
            return 0
        if o.cmd == "select":
            kept, dropped = select(o.wdk1, o.emit_dir, o.verdict, o.out_dir)
            print("select: %d EXACT variants kept, %d dropped -> %s" % (kept, dropped, o.out_dir))
            return 0
        n, notes = emit(o.glsl_dir, o.classes, o.out_dir, o.strict_floats, o.dksh_prefix)
        for x in notes:
            print("note: " + x, file=sys.stderr)
        print("emit: %d variants -> %s" % (n, o.out_dir))
        return 0
    except (ValueError, OSError) as ex:
        print("shspec: %s" % ex, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
