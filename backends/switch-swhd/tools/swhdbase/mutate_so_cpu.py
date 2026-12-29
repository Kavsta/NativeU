#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Mutation check of the CPU stream-out tests: each mutation below breaks one rule of
# runtime/src/yexp/yexp_so_cpu.cpp (or the file named as a 4th field: the compiled-ahead kernels' runtime header, the
# output reuse) in a temporary copy (the source tree is never touched); the unit tests must fail for every one. The
# tests run as test_so_cpu.sh does: once with the empty compiled-ahead table (writing the kernels), once with them, once
# with the whole-program kernels on (base/p7).
# Usage: tools/swhdbase/mutate_so_cpu.py [NAME-SUBSTRING...]   (only the mutations whose name contains one)
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "runtime/src/yexp")
TEST = os.path.join(ROOT, "tools/swhdbase/test_so_cpu.cpp")
MUTATIONS = [
    ("legacy multiply zero rule", "return (a == 0.0f || b == 0.0f) ? 0.0f : a * b;", "return a * b;"),
    ("ADD_INT", "t[l] = src(op.s[0], l) + src(op.s[1], l); break;", "t[l] = src(op.s[0], l) - src(op.s[1], l); break;"),
    ("CNDE_INT order", "src(op.s[0], l) == 0 ? src(op.s[1], l) : src(op.s[2], l)", "src(op.s[0], l) == 0 ? src(op.s[2], l) : src(op.s[1], l)"),
    # (a signed / unsigned swap of MULLO_INT is an equivalent mutant: the low word is the same)
    ("MULLO low word", "* int64_t(int32_t(src(op.s[1], l))));", "* int64_t(int32_t(src(op.s[1], l))) >> 16);"),
    ("MIN", "t[l] = b32(a < b ? a : b);", "t[l] = b32(a < b ? b : a);"),
    ("DOT4 broadcast", "for (int u = 0; u < 4; u++) T[u * kLanes + l] = b32(sum);", "T[l] = b32(sum);"),
    ("write before read", "if (!op.write) continue;\n                    memcpy(", "if (!op.write) continue;\n                    if (op.unit == 1) continue;\n                    memcpy("),
    ("PS not kept", "if (units >> 4 & 1) memcpy(PS.data()", "if (false) memcpy(PS.data()"),
    ("masked write fills GPR", "op.write = uint8_t((a1 >> 4) & 1);", "op.write = 1;"),
    ("neg ignored", "if (o.neg) v ^= 0x80000000u;", ""),
    ("abs ignored", "if (o.abs) v &= 0x7FFFFFFFu;", ""),
    ("omod table", "op.omod == 1 ? 2.0f", "op.omod == 1 ? 4.0f"),
    ("clamp ignored", "if (op.clamp) v = v > 0.0f", "if (false) v = v > 0.0f"),
    ("two literal slots", "const uint32_t slots = literalMask & 0xC ? 2 : 1;", "const uint32_t slots = 1;"),
    ("kcache 16-entry lock", "(kc.mode[b] == 1 && idx >= 16)", "(kc.mode[b] == 1 && idx >= 32)"),
    ("cfile register", "kRegVsAluConst0 + (sel - 256) * 4 + chan", "kRegVsAluConst0 + (sel - 256) * 4"),
    ("VFETCH clamp", "idx = idx < 0 ? 0 : int32_t(last);", "idx = 0;"),
    ("VFETCH select one", "s == 4 ? 0u : 0x3F800000u;", "s == 4 ? 0u : 0u;"),
    ("predication allowed", 'if ((a0 >> 29) & 3) return fail("predicated ALU instruction");', ""),
    ("burst allowed", 'if ((w1 >> 17) & 0xF) return fail("stream-out write with a burst", (w1 >> 17) & 0xF);', ""),
    ("stream room", "cap[b] = uint32_t(std::min<uint64_t>((size - offset) / stride[b], total));", "cap[b] = uint32_t(total);"),
    ("offset not advanced", "regs[kRegStrmoutOffset0 + 4 * b] += r.bytes[b];", ""),
    ("buffer enable ignored", "!(enabled >> b & 1)", "false"),
    ("instance id", "inst = uint32_t(i / d.count);", "inst = 0;"),
    ("instance divisor", "inst / std::max<uint32_t>(at.divisor, 1)", "inst"),
    ("attribute endian", "return a.endian == 2 ? __builtin_bswap32(v) : v;", "return v;"),
    ("2_10_10_10 sign", "if (c[i] & 0x200) c[i] |= int32_t(0xFFFFFC00u);", ""),
    ("snorm clamp", "return b32(std::max(float(v) / scale, -1.0f));", "return b32(float(v) / scale);"),
    ("half subnormal", "float f = float(m) * (1.0f / 16777216.0f);", "float f = 0.0f;"),
    ("8888 swap", "for (int i = 0; i < 4; i++) b[i] = p[3 - i];", "memcpy(b, p, 4);"),
    ("dest select 5", "s == 5 ? one : 0u;", "s == 5 ? 0u : 0u;"),
    ("oob attribute counted", "            } else\n                                r.oobFetches++;", "            }"),
    # the fast engine (run_fast_part / build_plan) and the helper split
    ("fast: legacy multiply in ALU", "case kMul: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(mulzv(f32(YSO_A), f32(YSO_B))); break;", "case kMul: YSO_IVDEP for (uint32_t l = 0; l < L; l++) o[l] = b32(f32(YSO_A) * f32(YSO_B)); break;"),
    ("fast: DOT4 sum order", "o[l] = b32(((p0 + p1) + p2) + p3);\n                        }\n                    } else {", "o[l] = b32((p0 + p1) + (p2 + p3));\n                        }\n                    } else {"),
    ("fast: DOT4 legacy sum order", "o[l] = b32(((p0 + p1) + p2) + p3);\n                        }\n                    }\n                }", "o[l] = b32(p0 + (p1 + (p2 + p3)));\n                        }\n                    }\n                }"),
    ("fast: direct write ignores group reads", "direct = std::find(reads.begin(), reads.end(), gpr) == reads.end();", "direct = true;"),
    ("fast: direct write ignores a second writer", "if (j != i && o2.write && o2.dstSlot == op.dstSlot && o2.dstComp == op.dstComp) direct = false;", ""),
    ("fast: PV not redirected", "            newPv[op.unit] = out;\n            if (op.write && !direct)", "            if (!direct) newPv[op.unit] = out;\n            if (op.write && !direct)"),
    ("fast: DOT4 modifier row", "out = uint16_t(k.pvBase[ws] + op.unit);\n                    PAlu a;", "PAlu a;"),
    ("fast: zero rows", "if (row < S * 4 && !written[row]) zero[row] = 1;", "(void)row;"),
    ("fast: neg mask", "if (o.neg) p.xm = 0x80000000u;", ""),
    ("fast: abs mask", "if (o.abs) p.am = 0x7FFFFFFFu;", ""),
    ("fast: CNDE order", "o[l] = x == 0 ? y : z;", "o[l] = x == 0 ? z : y;"),
    ("fast: strided input endian", "for (uint32_t l = l0; l < n; l++) o[l] = __builtin_bswap32(rd32le(q + size_t(l) * st));", "for (uint32_t l = l0; l < n; l++) o[l] = rd32le(q + size_t(l) * st);"),
    ("fast: strided input one run", "const bool oneRun = (first / d.count) == ((first + n - 1) / d.count);", "const bool oneRun = true;"),
    ("fast: whole attribute range", "x.whole = end <= x.size &&", "x.whole = end <= x.size + 64 &&"),
    ("fast: whole uniform block", "fetchWhole[i] = base && size >= 16 &&", "fetchWhole[i] = base &&"),
    ("fast: const oob once", "if (lo == 0 && hi > 0) r.oobFetches++;", "r.oobFetches++;"),
    ("fast: stream room per part", "const uint32_t m = uint32_t(std::min<uint64_t>(n, cap[b] - first));", "const uint32_t m = n;"),
    ("fast: part range", "for (uint64_t first = lo; first < hi; first += L) {", "for (uint64_t first = 0; first < hi; first += L) {"),
    ("trans unit for second element", "if (trans_only(op.op) || (units >> unit & 1)) unit = 4;", "if (trans_only(op.op)) unit = 4;"),
    # the inputs step stores only the rows a later step can read
    ("inputs: needed rows", "if (row < S * 4 && inputsSeen && !writtenSinceInputs[row]) k.inputNeeded[row] = 1;",
     "if (row < S * 4 && inputsSeen && !writtenSinceInputs[row] && row % 4 != 1) k.inputNeeded[row] = 1;"),
    ("inputs: written-before reset at CALL_FS", "            std::fill(writtenSinceInputs.begin(), writtenSinceInputs.end(), 0);", ""),
    ("inputs: transposed column", "if (dstc[c] && at.ds[c] < 4) vst1q_u32(dstc[c] + l, col[at.ds[c]]);", "if (dstc[c] && at.ds[c] < 4) vst1q_u32(dstc[c] + l, col[c]);"),
    ("inputs: transposed endian", "if (at.endian == 2) v[j] = vreinterpretq_u32_u8(vrev32q_u8(vreinterpretq_u8_u32(v[j])));", ""),
    ("inputs: transposed pairs", "col[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));",
     "col[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t3)));"),
    ("inputs: stepped vertex id", "if (++rem == d.count) {", "if (++rem > d.count) {"),
    ("inputs: rows read before CALL_FS cleared", "if (!(z < S4 && inputs[z] && need[z] && !k.readBeforeInputs[z])) zrows.push_back(z);",
     "if (!(z < S4 && inputs[z] && need[z])) zrows.push_back(z);"),
    # the compiled-ahead kernels: generator (yexp_so_cpu.cpp) and operations (yexp_so_aot_rt.h)
    ("aot: DOT4 legacy multiply", '"yso_mul" : "yso_mulz"', '"yso_mul" : "yso_mul"'),
    ("aot: DOT4 sum order", '" = yso_add(yso_add(yso_add(" + p(0) + ", " + p(1) + "), " + p(2) +',
     '" = yso_add(yso_add(" + p(0) + ", yso_add(" + p(1) + ", " + p(2) + ")" +'),
    ("aot: MULADD legacy", 'v = "yso_add(yso_mulz(" + a', 'v = "yso_add(yso_mul(" + a'),
    ("aot: CNDE order", 'v = "yso_cnde(" + a + ", " + b + ", " + c + ")";', 'v = "yso_cnde(" + a + ", " + c + ", " + b + ")";'),
    ("aot: abs", 'if (o.abs) v = "yso_abs(" + v + ")";', ""),
    ("aot: neg", 'if (o.neg) v = "yso_neg(" + v + ")";', ""),
    ("aot: omod kind", 'v = "yso_omod" + u(op.omod) + "(" + v + ")";', 'v = "yso_omod" + u(1) + "(" + v + ")";'),
    ("aot: clamp", 'if (float_op(op.op) && op.clamp) v = "yso_clamp(" + v + ")";', ""),
    ("aot: SUB_INT", 'v = "yso_isub(" + a', 'v = "yso_iadd(" + a'),
    ("aot: PV of the previous group", "for (int q = 0; q < 5; q++) pv[q] = npv[q];", "for (int q = 0; q < 5; q++) if (pv[q].empty()) pv[q] = npv[q];"),
    ("aot: last writer wins", "            cur[r] = t[x];\n            written[r] = 1;", "            if (!written[r]) cur[r] = t[x];\n            written[r] = 1;"),
    ("aot: live-out stores", "if (em.written[r] && after[r]) em.body +=", "if (em.written[r] && after[r] && r % 4 != 3) em.body +="),
    ("aot: stream rows live", "if (sm.compMask >> c & 1) out[sm.srcSlot * 4u + c] = 1;", "if (sm.compMask >> c & 1 && c) out[sm.srcSlot * 4u + c] = 1;"),
    ("aot: fetch source live", "        out[f.srcSlot * 4u + f.srcComp] = 1;", ""),
    ("aot: plan shape check", "if (a.lanes != kLanes || a.rows != k.rows ||", "if (a.lanes != kLanes ||"),
    ("aot: hash sees opcodes", "w.insert(w.end(), {op.op, op.unit,", "w.insert(w.end(), {0u, op.unit,"),
    ("aot: segments in the plan", "k.asteps.push_back(k.steps[i].kind == kGroup ? Step{kGroup, k.segments++} : k.steps[i]);",
     "k.asteps.push_back(k.steps[i].kind == kGroup ? Step{kGroup, k.segments++ * 0} : k.steps[i]);"),
    ("rt: add operand order", '"fadd %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b)', '"fadd %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(b), "w"(a)', "yexp_so_aot_rt.h"),
    ("rt: mul operand order", '"fmul %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b)', '"fmul %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(b), "w"(a)', "yexp_so_aot_rt.h"),
    ("rt: legacy zero rule", "vandq_u32(vtstq_u32(a, m), vtstq_u32(b, m))", "vandq_u32(vtstq_u32(a, m), vtstq_u32(a, m))", "yexp_so_aot_rt.h"),
    ("rt: MAX ties", "vbslq_u32(vcgeq_f32(", "vbslq_u32(vcgtq_f32(", "yexp_so_aot_rt.h"),
    ("rt: MIN NaN", "vbslq_u32(vcltq_f32(vreinterpretq_f32_u32(a), vreinterpretq_f32_u32(b)), a, b)", "vbslq_u32(vcltq_f32(vreinterpretq_f32_u32(b), vreinterpretq_f32_u32(a)), b, a)", "yexp_so_aot_rt.h"),
    ("rt: clamp top", "vcltq_f32(f, vdupq_n_f32(1.0f)), v, vdupq_n_u32(0x3F800000u)", "vcleq_f32(f, vdupq_n_f32(1.0f)), v, vdupq_n_u32(0x3F800000u)", "yexp_so_aot_rt.h"),
    ("rt: omod 2", "yso_mul(v, vdupq_n_u32(0x40000000u))", "yso_mul(v, vdupq_n_u32(0x40800000u))", "yexp_so_aot_rt.h"),
    # (base/p7) the whole-program kernels: engine side (yexp_so_cpu.cpp), generator, runtime helpers (yexp_so_aot_rt.h)
    ("whole: oob not added", "r.oobFetches += wc.oob;", ""),
    ("whole: split_safe skipped", "whole = whole && split_safe(k, regs, attrs, attrCount, d);", ""),
    ("whole: fetch block not checked", "for (size_t i = 0; i < k.fetches.size(); i++) whole = whole && fetchWhole[i];", ""),
    ("whole: stream room per chunk", "const uint32_t m = cap[b] && first < cap[b] ? uint32_t(std::min<uint64_t>(n, cap[b] - first)) : 0;",
     "const uint32_t m = cap[b] ? n : 0;"),
    ("whole: zero rows not cleared", "        for (uint16_t z : zrows) std::fill_n(row(z), L, 0u);\n        if (whole) {", "        if (whole) {"),
    ("whole: lane decode divisor", "idx[l] = at.perInstance ? inst[l] / std::max<uint32_t>(at.divisor, 1) : vid[l];", "idx[l] = at.perInstance ? inst[l] : vid[l];"),
    ("whole: valid lanes", "const uint32_t valid = c.n > l ? c.n - l : 0;", "const uint32_t valid = 4;"),
    ("whole: fetch select one", 'sel == 4 ? std::string("yso_dup(0u)") : std::string("yso_one()")', 'std::string("yso_dup(0u)")'),
    ("whole: fetch reads before writes", "const std::string idx = em.reg(f.srcSlot * 4u + f.srcComp);  // (read before the writes below)",
     "const std::string idx = \"yso_dup(0u)\";"),
    ("whole: stream component offset", '"ull, c.streamStride[" + u(sm.buffer)', '"ull, c.streamStride[" + u(sm.buffer ^ 1)'),
    ("whole: fetch transpose", "out[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t1), vreinterpretq_u64_u32(t3)));",
     "out[1] = vreinterpretq_u32_u64(vtrn1q_u64(vreinterpretq_u64_u32(t0), vreinterpretq_u64_u32(t2)));", "yexp_so_aot_rt.h"),
    ("whole: fetch oob not counted", "oob += j < valid;\n        }\n        v[j]", "}\n        v[j]", "yexp_so_aot_rt.h"),
    ("whole: fetch clamp", "i = i < 0 ? 0 : int32_t(last);\n            oob += j < valid;\n        }\n        v[j]",
     "oob += j < valid;\n        }\n        v[j]", "yexp_so_aot_rt.h"),
    ("whole: stream room in kernel", "const uint32_t m = room - lane0 < 4 ? room - lane0 : 4;\n    for (uint32_t j = 0; j < m; j++) memcpy(dst + size_t(lane0 + j) * stride + at, &w[j], 4);",
     "const uint32_t m = 4;\n    for (uint32_t j = 0; j < m; j++) memcpy(dst + size_t(lane0 + j) * stride + at, &w[j], 4);", "yexp_so_aot_rt.h"),
    ("whole: stream stride check", "if (!dst || at + 4 > stride || lane0 >= room) return;\n    uint32_t w[4];",
     "if (!dst || lane0 >= room) return;\n    uint32_t w[4];", "yexp_so_aot_rt.h"),
    # (base/p8) the helper's spin between draws (yexp_so_split.cpp)
    ("helper: never spins", "if (worked && spinNs_) {", "if (false) {", "yexp_so_split.cpp"),
    ("helper: spin hit not counted", "if (seen) spinHits_.fetch_add(1, std::memory_order_relaxed);", "", "yexp_so_split.cpp"),
    # (spinning without the word: 16 polls with a zero limit, near-equivalent; the time limit itself instead)
    ("helper: spin without a time limit", "if ((i & 15) == 0 && now_ns() - t0 >= spinNs_) break;", "", "yexp_so_split.cpp"),
    ("helper: wake not counted", "        wakes_.fetch_add(1, std::memory_order_relaxed);\n", "", "yexp_so_split.cpp"),
    ("helper: worked not set", "        state_.store(kDone, std::memory_order_release);\n        worked = true;", "        state_.store(kDone, std::memory_order_release);", "yexp_so_split.cpp"),
    # output reuse (yexp_so_reuse.cpp) and the dependencies it compares (draw_deps)
    ("reuse: inputs compared", "            if (memcmp(mem.base + r.addr, s.data.data() + at, r.size)) return false;",
     "            if (list == &s.deps.out && memcmp(mem.base + r.addr, s.data.data() + at, r.size)) return false;", "yexp_so_reuse.cpp"),
    ("reuse: outputs compared", "            if (memcmp(mem.base + r.addr, s.data.data() + at, r.size)) return false;",
     "            if (list == &s.deps.in && memcmp(mem.base + r.addr, s.data.data() + at, r.size)) return false;", "yexp_so_reuse.cpp"),
    ("reuse: registers compared", "if (s.deps.sig == dp.sig && ", "if (", "yexp_so_reuse.cpp"),
    ("reuse: offsets advanced on a hit", "            finish(k, regs, s.result);", "", "yexp_so_reuse.cpp"),
    ("reuse: cold slots", "            s.coldLeft = 120;", "            s.coldLeft = 0;", "yexp_so_reuse.cpp"),
    ("deps: c-file constants", "if (c.kind == kCfile) dp.sig.push_back(regs[c.value]);", ""),
    ("deps: whole uniform block", "if (base && !add_in(base, uint64_t(size) + 1)) return false;", "if (base && !add_in(base, 16)) return false;"),
    ("deps: attribute element end", "end = std::min<uint64_t>(hi * stride + at.offset + nb, size);", "end = std::min<uint64_t>(hi * stride + at.offset, size);"),
    ("deps: base vertex", "            hi = uint64_t(d.baseVertex) + d.count - 1;\n        }\n        // (vertex ids", "            hi = uint64_t(d.count) - 1;\n        }\n        // (vertex ids"),
    ("deps: overlap", "            if (lo < uint64_t(r.addr) + r.size && r.addr < hi) return false;", ""),
]
FILES = ("yexp_so_cpu.h", "yexp_so_cpu.cpp", "yexp_so_split.h", "yexp_so_split.cpp", "yexp_so_reuse.h", "yexp_so_reuse.cpp",
         "yexp_so_aot_rt.h", "yexp_so_aot_stub.cpp")

def run(name, text):
    d = tempfile.mkdtemp(prefix="so_mut_")
    try:
        for h in FILES: shutil.copy(os.path.join(SRC, h), d)
        with open(os.path.join(d, name), "w") as f: f.write(text)
        def build(exe, table):
            c = subprocess.run([os.environ.get("CXX", "clang++"), "-std=c++20", "-O1", "-ffp-contract=off", "-w", "-I", d, TEST,
                                os.path.join(d, "yexp_so_cpu.cpp"), os.path.join(d, "yexp_so_split.cpp"),
                                os.path.join(d, "yexp_so_reuse.cpp"), table, "-o", exe], capture_output=True, text=True)
            if c.returncode: return "build failed: " + (c.stderr.strip().splitlines()[-1][:160] if c.stderr.strip() else "")
            return None
        exe, gen = os.path.join(d, "t"), os.path.join(d, "gen.cpp")
        err = build(exe, os.path.join(d, "yexp_so_aot_stub.cpp"))
        if err: return err
        r = subprocess.run([exe], capture_output=True, text=True, timeout=300, env=dict(os.environ, SO_AOT_EMIT=gen))
        if r.returncode: return "fail"
        err = build(exe + "a", gen)
        if err: return "fail (" + err + ")"  # (generated code that does not compile is caught too)
        r = subprocess.run([exe + "a"], capture_output=True, text=True, timeout=300, env=dict(os.environ, SO_AOT="1"))
        if r.returncode: return "fail"
        # (base/p7) and with the whole-program kernels on
        r = subprocess.run([exe + "a"], capture_output=True, text=True, timeout=300, env=dict(os.environ, SO_AOT="1", SO_WHOLE="1"))
        return "pass" if r.returncode == 0 else "fail (whole)"
    except subprocess.TimeoutExpired:
        return "fail (timeout)"
    finally:
        shutil.rmtree(d)

texts = {f: open(os.path.join(SRC, f)).read() for f in FILES}
if run("yexp_so_cpu.cpp", texts["yexp_so_cpu.cpp"]) != "pass": sys.exit("the unmutated source does not pass its tests")
only = sys.argv[1:]
# every (mutation, place) as one job; MUT_JOBS in parallel (default 1)
jobs = []
for m in MUTATIONS:
    name, old, new = m[:3]
    if only and not any(o in name for o in only): continue
    fname = m[3] if len(m) > 3 else "yexp_so_cpu.cpp"
    base = texts[fname]
    n = base.count(old)
    if n == 0:
        jobs.append((name, None, None)); continue
    at = -1
    for i in range(n):
        at = base.index(old, at + 1)
        jobs.append((f"{name}{f' #{i + 1}' if n > 1 else ''}", fname, base[:at] + new + base[at + len(old):]))
from concurrent.futures import ThreadPoolExecutor
def one(j):
    label, fname, text = j
    return label, ("stale" if fname is None else run(fname, text))
survived = mutants = 0
with ThreadPoolExecutor(max_workers=int(os.environ.get("MUT_JOBS", "1"))) as ex:
    for label, res in ex.map(one, jobs):
        ok = res.startswith("fail")
        mutants += 1
        survived += not ok
        print(f"{'killed ' if ok else 'SURVIVED'} {label} ({res})", flush=True)
print(f"{mutants - survived} of {mutants} mutations killed")
sys.exit(1 if survived else 0)
