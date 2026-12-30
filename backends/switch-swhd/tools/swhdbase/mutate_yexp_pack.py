#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0. Mutation check of yexp_pack.py: each mutant (one textual change) must make
# test_yexp_pack.py fail. Usage: python3 tools/swhdbase/mutate_yexp_pack.py   -> "killed N/M", exit 1 if any survive.
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = open(os.path.join(HERE, "yexp_pack.py")).read()
MUTANTS = [
    ("{WGS1_VS: 0x1111, WGS1_GS: 0x3333}.get(int(stage), 0x2222)", "{WGS1_VS: 0x2222, WGS1_GS: 0x3333}.get(int(stage), 0x1111)"),  # hash seeds
    ("{WGS1_VS: 0x1111, WGS1_GS: 0x3333}.get(int(stage), 0x2222)", "{WGS1_VS: 0x1111}.get(int(stage), 0x2222)"),  # (YEXP_GS) GS seed
    ("out.append((d[i + 1], h, bytes(d[i:i + 18 + packed])))", "out.append((bool(d[i + 1]), h, bytes(d[i:i + 18 + packed])))"),  # GS read as VS
    ('return struct.pack("<BBQII", 1, int(vertex), h, len(z), len(glsl)) + z', 'return struct.pack("<BBQII", 1, 1 if vertex else 0, h, len(z), len(glsl)) + z'),
    ('rb"//@@ (?:(vs|ps|gs) ([0-9a-f]{16})', 'rb"//@@ (?:(vs|ps) ([0-9a-f]{16})'),  # gs text dropped
    ("STAGE_OF_WGS1 = {WGS1_PS: STAGE_PS, WGS1_VS: STAGE_VS, WGS1_GS: STAGE_GS}", "STAGE_OF_WGS1 = {WGS1_PS: STAGE_PS, WGS1_VS: STAGE_VS, WGS1_GS: STAGE_VS}"),
    ("h ^= h >> 32", "h ^= h >> 31"),                                                  # hash mix
    ("return h ^ (h >> 29)", "return h"),
    ("if g is None or glsl_hash(g, v) != h:", "if g is None:"),                                         # no hash check on ingest
    ("if sha in done:", "if False:"),                                                  # re-ingest
    ("e[1 if origin == \"hw\" else 2] = 1", "e[2] = 1"),                               # origin lost
    ('return "hw" if ("hw" in parts or "hwlogs" in parts) else "rig"', 'return "rig"'),
    ("todo = [union[h] for h in sorted(union) if h not in recs]", "todo = [union[h] for h in sorted(union)]"),  # not incremental
    ('cdir = os.path.join(a.cache, "%016x" % uam + (', 'cdir = os.path.join(a.cache, "x" + ('),  # cache not keyed by uamId
    ("order = sorted(union, key=lambda h: (TIERS.index(tier[h]), h))", "order = sorted(union)"),  # tiers ignored
    ('TIERS = ("hw", "rig", "run", "cemu")', 'TIERS = ("rig", "hw", "run", "cemu")'),
    ("if left_out or code + aligned(n) > budget:", "if code + aligned(n) > budget:"),  # skip-and-continue
    ("if n == 0:\n            failed.append(h)\n            continue", "if n == 0:\n            failed.append(h)"),  # failures packed
    ("stamp_trailer(len(body), uam, a.stamp, flags)", "stamp_trailer(len(body) + 1, uam, a.stamp, flags)"),
    ("stamp_trailer(len(body), uam, a.stamp, flags)", "stamp_trailer(len(body), 0, a.stamp, flags)"),
    ('STAMP_MAGIC + struct.pack("<IIIQ", STAMP_VERSION, records, flags, uam)', 'STAMP_MAGIC + struct.pack("<IIIQ", STAMP_VERSION, records, flags, uam ^ 1)'),
    ("if len(t) >= STAMP_TEXT", "if len(t) > STAMP_TEXT"),
    ("if len(d) - end != STAMP_SIZE", "if len(d) - end < STAMP_SIZE"),
    ("if ns is not None and st[2] != ns:", "if False:"),
    ("if st[0] != with_dksh:", "if False:"),
    ("if ns is None:\n        problems.append", "if False:\n        problems.append"),
    ("if end != len(d):  # a write cut short", "if False:  # a write cut short"),
    ("if end[0] != len(d):  # a write cut short", "if False:  # a write cut short"),
    ("except (zlib.error, ValueError):", "except ValueError:"),
    ('cdir = os.path.join(a.cache, "%016x" % uam + ("-" + a.cache_salt if a.cache_salt else ""))', 'cdir = os.path.join(a.cache, "%016x" % uam)'),
    ("return EXIT_DROPPED if bad_total else 0", "return 0"),
    ('key = hashlib.sha256(b"strict_mul=%d|semantic-counts 1|runtime-transform 1|" % STRICT_MUL[a.strict_mul])', 'key = hashlib.sha256(b"semantic-counts 1|runtime-transform 1|")'),
    ("env = dict(os.environ, YEXP_STRICT_MUL=a.strict_mul)  # translate.cpp", "env = dict(os.environ)  # translate.cpp"),
    ("flags = STAMP_HAS_STRICT | STRICT_MUL[a.strict_mul]", "flags = STAMP_HAS_STRICT"),
    ('key = hashlib.sha256(b"strict_mul=%d|" % STRICT_MUL[a.strict_mul] + m)', 'key = hashlib.sha256(m)'),
    ("        if i + 9 + packed > len(body):\n            break\n", ""),
    ("    recs = set()", "    recs = []"),
    ("    if not a.game_dir:\n        return [], 0\n", ""),
    ("struct.unpack_from(\"<I\", d, 4)[0] != WSM1_VERSION", "False"),
    ("if h not in union else (\"failed\"", "if h in union else (\"failed\""),
    ("for h in sorted(failed)]", "for h in sorted(failed)][:0]"),
    ("if a.no_cemu or not", "if not"),
    ('if old.startswith("translate-"):', 'if False:'),
    ("if not os.path.exists(out):\n        for old in os.listdir(cache_dir):  # only", "if True:\n        for old in os.listdir(cache_dir):  # only"),                                       # translate every time
    ("if h not in union:\n                union[h] = (v, h, rec)\n                tier[h] = t", "union[h] = (v, h, rec)\n                tier[h] = t"),
    ("if m[4]:\n            return out", "if m[4]:\n            pass"),
    ("if not m or (m[3] and end + 1 + int(m[3]) > len(d)):", "if not m:"),
    # (yexpcanon) semantic slot counts of Cemu vertex states
    ("if regs.get(SQ_VTX_SEMANTIC_CLEAR, 0) != 0xFFFFFFFF:\n        return None", "if False:\n        return None"),
    ("        if v == 0xFF or v in seen:\n            return list(range(n + 1))", "        if v in seen:\n            return list(range(n + 1))"),
    ("        if v == 0xFF or v in seen:\n            return list(range(n + 1))", "        if v == 0xFF:\n            return list(range(n + 1))"),
    ("            return list(range(n + 1))\n        seen.add(v)", "            return list(range(n))\n        seen.add(v)"),
    ("    return list(range(33))", "    return list(range(32))"),
    ("x[6][SQ_VTX_SEMANTIC_CLEAR] = (0xFFFFFFFF << n) & 0xFFFFFFFF", "x[6][SQ_VTX_SEMANTIC_CLEAR] = (0xFFFFFFFF << n + 1) & 0xFFFFFFFF"),
    ("x[6][SQ_VTX_SEMANTIC_CLEAR] = (0xFFFFFFFF << n) & 0xFFFFFFFF", "x[6][SQ_VTX_SEMANTIC_CLEAR] = 0xFFFFFFFF << n"),
    ("                x[6] = dict(regs)\n", "                x[6] = dict(r[6])\n"),
    ("counts = semantic_counts(regs) if r[0] else None", "counts = semantic_counts(regs)"),
    ("        added += len(counts) - 1", "        added += len(counts)"),
    ("    if manifest_records(manifest) is None:\n        return manifest, 0\n", ""),
    ("    return manifest[:8] + b\"\".join(out), added", "    return b\"WSM1\" + struct.pack(\"<I\", 2) + b\"\".join(out), added"),
    ("        manifest, added = expand_semantic_counts(f.read(), runtime_states=True)", "        manifest, added = f.read(), 0"),
    ("expand_semantic_counts(f.read(), runtime_states=True)", "expand_semantic_counts(f.read())"),
    ("    if vte is None or (vte & 0x3F) == 0x3F:\n        return None", "    if vte is None:\n        return None"),
    ("    if vte is None or (vte & 0x3F) == 0x3F:\n        return None", "    if (vte or 0) & 0x3F == 0x3F:\n        return None"),
    ("    x[PA_CL_VTE_CNTL] = RUNTIME_VTE\n", ""),
    ("RUNTIME_VTE = 0x43F", "RUNTIME_VTE = 0x3F"),
    ("    x[PA_CL_CLIP_CNTL] = regs.get(PA_CL_CLIP_CNTL, 0) & ~DX_CLIP_SPACE_DEF\n", ""),
    ("PA_CL_CLIP_CNTL, PA_CL_VTE_CNTL, DX_CLIP_SPACE_DEF = 0xA204, 0xA206, 1 << 19", "PA_CL_CLIP_CNTL, PA_CL_VTE_CNTL, DX_CLIP_SPACE_DEF = 0xA204, 0xA206, 1 << 18"),
    ("        if t is not None:\n            forms.append(t)\n            added += 1", "        if t is not None:\n            forms.append(t)"),
    ("out.append(record if regs is r[6] else pack_record(r[:6] + [regs, r[7]]))", "out.append(record)"),
    ("    translated.append((manifest, out + \".map\"))", "    translated.append((open(P[\"manifest\"], \"rb\").read(), out + \".map\"))"),
    ("                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)\n        os.remove(mp)\n", "                           stdout=subprocess.PIPE, stderr=subprocess.PIPE)\n"),
    ("    return [vertex, h, n, prefix, compact, fetch, regs, d[o:]]", "    return [vertex, h, n, prefix, compact, fetch, regs, b\"\"]"),
    ('    items = sorted((a, v) for a, v in regs.items() if v)\n    d = struct.pack("<BQIQBI"', '    items = [(a, v) for a, v in regs.items() if v]\n    d = struct.pack("<BQIQBI"'),
    # (base/transstd) ingest title filter + purge
    ("            if not title_ok(path, a.game_text):  # (base/transstd)", "            if False:  # (base/transstd)"),
    ("    return not line or any(t.encode() in line for t in texts)", "    return any(t.encode() in (line or b'') for t in texts)"),
    ("    return not line or any(t.encode() in line for t in texts)", "    return True"),
    ("    if not texts:\n        return True\n    line = run_game_line(path)", "    line = run_game_line(path)"),
    ('    log = os.path.join(os.path.dirname(os.path.abspath(path)), "yexp.log")', '    log = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(path))), "yexp.log")'),
    ("    drop_src -= keep_src\n", ""),
    ("    drop_ask -= keep_ask\n", ""),
    ("    drop_man -= keep_man\n", ""),
    ("            if h in drop_src:", "            if h not in drop_src:"),
    ("        if asked.pop(h, None) is not None:", "        if asked.get(h) is not None:"),
    ("            os.remove(mp)\n            removed[2] += 1", "            removed[2] += 1"),
    ("    if a.purge_other:\n        r = purge_other(a, P, inputs)", "    if False:\n        r = purge_other(a, P, inputs)"),
    ('    if a.cmd == "ingest" and a.purge_other and not a.game_text:\n        die', '    if False:\n        die'),
    ("                shutil.copyfile(P[k], os.path.join(bak, os.path.basename(P[k])))", "                pass"),
]
killed = 0
with tempfile.TemporaryDirectory() as t:
    base = subprocess.run([sys.executable, os.path.join(HERE, "test_yexp_pack.py")], env=dict(os.environ, TMPDIR=t),
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if base.returncode:
        print("baseline: the unmodified yexp_pack.py fails its tests; no mutation result")
        sys.exit(2)
    for i, (a, b) in enumerate(MUTANTS):
        if SRC.count(a) != 1:
            print("mutant %d: pattern not found once: %r" % (i, a[:60]))
            sys.exit(2)
        p = os.path.join(t, "m%d.py" % i)
        open(p, "w").write(SRC.replace(a, b))
        env = dict(os.environ, YEXP_PACK_UNDER_TEST=p, TMPDIR=t)
        r = subprocess.run([sys.executable, os.path.join(HERE, "test_yexp_pack.py")], env=env,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ok = r.returncode != 0
        killed += ok
        if not ok:
            print("SURVIVED %d: %r -> %r" % (i, a[:70], b[:70]))
print("killed %d/%d" % (killed, len(MUTANTS)))
sys.exit(0 if killed == len(MUTANTS) else 1)
