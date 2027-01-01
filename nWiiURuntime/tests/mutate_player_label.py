#!/usr/bin/env python3
"""yoshi3p-p3label: mutants of runtime/player_label.h; each must make player_label_test fail.

  mutate_player_label.py BUILD_TOOLS_DIR [CXX]
  MUT_LIBS="a.o b.a" mutate_player_label.py - [CXX]     (link these instead of a build tree's libraries)

Same method as mutate_extra_panel.py: the header is mutated in a private copy of the include tree, only the
test TU is compiled per mutant and linked against existing libraries (header-only code).
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
RT = HERE.parent
REL = "runtime/player_label.h"

MUTANTS = [
    ("snorm10: sign", "const int s = (v & 0x200u) ? static_cast<int>(v) - 1024 : static_cast<int>(v);", "const int s = static_cast<int>(v);"),
    ("snorm10: clamp", "return std::max(-1.0f, static_cast<float>(s) / 511.0f);", "return static_cast<float>(s) / 512.0f;"),
    ("to_snorm10: mask", "return static_cast<uint32_t>(q) & 0x3FFu;", "return static_cast<uint32_t>(q) & 0x7FFu;"),
    ("normal: y field", "n[1] = snorm10(w >> 10);", "n[1] = snorm10(w >> 11);"),
    ("normal: z field", "n[2] = snorm10(w >> 20);", "n[2] = snorm10(w >> 10);"),
    ("normal: no normalise", "if (!(l > 1e-6f)) l = 1.0f;", "l = 1.0f;"),
    ("encode: z shift", "(to_snorm10(n[2] / l) << 20)", "(to_snorm10(n[2] / l) << 21)"),
    ("lerp: uv", "for (int k = 0; k < 2; ++k) r.uv[k] = a.uv[k] + (b.uv[k] - a.uv[k]) * t;", "for (int k = 0; k < 2; ++k) r.uv[k] = a.uv[k];"),
    ("lerp: position", "r.p[k] = a.p[k] + (b.p[k] - a.p[k]) * t;", "r.p[k] = a.p[k];"),
    ("parts: no index join", "        join(m.idx[t + 1], m.idx[t]);\n        join(m.idx[t + 2], m.idx[t]);\n", ""),
    ("parts: no position join", "        if (!fresh) join(i, it->second);\n", ""),
    ("three: list check", "if (in.v.empty() || in.idx.size() < 3 || in.idx.size() % 3 != 0) return out;", "if (in.v.empty() || in.idx.size() < 3) return out;"),
    ("three: index range", "        if (i >= in.v.size()) return out;", "        if (false) return out;"),
    ("three: digit = leftmost", "if (in.v[i].p[0] > in.v[right].p[0]) right = i;", "if (in.v[i].p[0] < in.v[right].p[0]) right = i;"),
    ("three: cut inside", "if (!(ymax > cut && ymin < cut)) return out;", "if (!(ymax > cut)) return out;"),
    ("three: cut inside low", "if (!(ymax > cut && ymin < cut)) return out;", "if (!(ymin < cut)) return out;"),
    ("three: no height fit", "auto fit = [&](float y) { return ymin + (y - lo) * scale; };", "auto fit = [&](float y) { return y; };"),
    ("three: mirror line", "v.p[1] = 2.0f * cut - v.p[1];", "v.p[1] = -v.p[1];"),
    ("three: normal kept", "                    v.n[1] = -v.n[1];\n", ""),
    ("three: winding kept", "else out.idx.insert(out.idx.end(), {first, first + k + 1, first + k});", "else out.idx.insert(out.idx.end(), {first, first + k, first + k + 1});"),
    ("three: P dropped", "            out.idx.insert(out.idx.end(), in.idx.begin() + static_cast<long>(t), in.idx.begin() + static_cast<long>(t) + 3);\n            continue;", "            continue;"),
    ("three: clip keeps all", "if (da >= 0) poly.push_back(a);", "poly.push_back(a);"),
    ("three: no clip point", "if ((da >= 0) != (db >= 0)) poly.push_back(lerp(a, b, da / (da - db)));", "if ((da >= 0) != (db >= 0)) poly.push_back(a);"),
    ("three: one half", "for (int half = 0; half < 2; ++half) {", "for (int half = 0; half < 1; ++half) {"),
    ("parse: rebuild required", "if (seen != 1 || s.rebuild == 0) throw", "if (false) throw"),
    ("parse: region align", "if (s.region == 0 || (s.region & 0xFFF) != 0 ||", "if (s.region == 0 ||"),
    ("parse: region low", "s.region_size < 0x4000 ||", ""),
    ("parse: region high", "s.region_size > 0x100000 ||", ""),
    ("parse: region pages", "        (s.region_size & 0xFFF) != 0)\n", "        false)\n"),
    ("parse: source", "if (s.source > 15) throw", "if (s.source > 16) throw"),
    ("parse: stride", "if (s.stride < 4 || s.stride > 0x4000) throw", "if (s.stride > 0x4000) throw"),
    ("parse: cut range", "if (n < -10000 || n > 10000) throw", "if (n < -10000) throw"),
    ("parse: cut hex", "const long long n = number(k, v, 10);", "const long long n = number(k, v, 16);"),
    ("parse: negatives", "if (n < 0) throw std::runtime_error(\"label spec: bad value for \" + std::string(k));", "(void)n;"),
    ("parse: unknown key ok", "if (!known) throw std::runtime_error(\"label spec: unknown key \" + std::string(k));", ""),
    ("parse: expect flag", "if (k == \"expect\") s.has_expect = true;", ""),
    ("enabled: 0 on", "return env == nullptr || *env == '\\0' || std::strtol(env, nullptr, 10) > 0;", "return true;"),
    ("rel: zero", "return o == 0 ? 0 : at + o;", "return at + o;"),
    ("set_rel: zero", "m.write32(at, target == 0 ? 0 : target - at, 0);", "m.write32(at, target - at, 0);"),
    ("source: magic", "if (m.read32(fshp, 0) != 0x46534850u) return false;", ""),
    ("source: lods", "if (m.read8(fshp + 0x17, 0) != 1) return false;", ""),
    ("source: fvtx magic", "if (s.fvtx == 0 || s.mesh == 0 || m.read32(s.fvtx, 0) != 0x46565458u) return false;", "if (s.fvtx == 0 || s.mesh == 0) return false;"),
    ("source: attr count", "if (nattr != 3 || nbuf != 1) return false;", "if (nattr < 3) return false;"),
    ("source: buffer index", "if (a[i].buffer != 0) return false;", ""),
    ("source: formats", "if (s.pos.format != kFmtFloat3 || s.nrm.format != kFmtSnorm1010102 || s.uv.format != kFmtUnorm1616) return false;", "if (s.pos.format != kFmtFloat3) return false;"),
    ("source: stride low", "if (s.stride < 20 || s.stride > 0x100", "if (s.stride > 0x100"),
    ("source: buffer size", "static_cast<uint64_t>(s.vcount) * s.stride > vsize)", "false)"),
    ("source: attr bounds", "if (s.pos.offset + 12 > s.stride || s.nrm.offset + 4 > s.stride || s.uv.offset + 4 > s.stride) return false;", ""),
    ("source: prim", "if (m.read32(s.mesh, 0) != kPrimTriangles || m.read32(s.mesh + 4, 0) != kIndexU16) return false;", "if (m.read32(s.mesh + 4, 0) != kIndexU16) return false;"),
    ("source: index fmt", "if (m.read32(s.mesh, 0) != kPrimTriangles || m.read32(s.mesh + 4, 0) != kIndexU16) return false;", "if (m.read32(s.mesh, 0) != kPrimTriangles) return false;"),
    ("source: submeshes", "if (m.read16(s.mesh + 0xC, 0) != 1 || m.read32(s.mesh + 0x18, 0) != 0) return false;", "if (m.read32(s.mesh + 0x18, 0) != 0) return false;"),
    ("source: first vertex", "if (m.read16(s.mesh + 0xC, 0) != 1 || m.read32(s.mesh + 0x18, 0) != 0) return false;", "if (m.read16(s.mesh + 0xC, 0) != 1) return false;"),
    ("source: submesh range", "m.read32(sub, 0) != 0 || m.read32(sub + 4, 0) != s.icount) return false;", "false) return false;"),
    ("source: ibuf size", "m.read32(s.ibuf + 4, 0) < s.icount * 2) return false;", "false) return false;"),
    ("decode: uv v", "v.uv[1] = m.read16(at + s.uv.offset + 2, 0) / 65535.0f;", "v.uv[1] = m.read16(at + s.uv.offset, 0) / 65535.0f;"),
    ("clone: name rel", "constexpr uint32_t kFshpRels[] = {0x04, 0x20, 0x24, 0x28, 0x2C, 0x30, 0x34};", "constexpr uint32_t kFshpRels[] = {0x20, 0x24, 0x28, 0x2C, 0x30, 0x34};"),
    ("clone: attr rel", "constexpr uint32_t kFvtxRels[] = {0x10, 0x14, 0x18};", "constexpr uint32_t kFvtxRels[] = {0x14, 0x18};"),
    ("clone: lod count", "    m.write32(lod + 8, ni, 0);\n", ""),
    ("clone: submesh count", "    m.write32(sub + 4, ni, 0);\n", ""),
    ("clone: index size", "    m.write32(ibuf + 4, ni * 2, 0);\n", ""),
    ("clone: index rel", "    set_rel(m, ibuf + 0x14, idata);\n", ""),
    ("clone: vertex count", "    m.write32(fvtx + 8, nv, 0);\n", ""),
    ("clone: vertex size", "    m.write32(vbuf + 4, nv * s.stride, 0);\n", ""),
    ("clone: vertex rel", "    set_rel(m, vbuf + 0x14, vdata);\n", ""),
    ("clone: spare bytes", "        copy(to, src0, s.stride & ~3u);\n", ""),
    ("clone: index align", "const uint32_t vdata = idata + align_up(static_cast<uint32_t>(mesh.idx.size()) * 2, 0x100);", "const uint32_t vdata = idata + static_cast<uint32_t>(mesh.idx.size()) * 2;"),
    ("label: version unchecked", "return m.read32(spec_.rebuild + spec_.expect_at, 0) == spec_.expect;", "return true;"),
    ("label: version fault", "        } catch (const GuestFault&) {\n            return false;\n        }\n    }\n\n    // The model", "        } catch (const GuestFault&) {\n            return true;\n        }\n    }\n\n    // The model"),
    ("label: sub model", "return sub != 0 ? m.read32(sub + spec_.w_sub_model, 0) : m.read32(wrapper + spec_.w_model, 0);", "return m.read32(wrapper + spec_.w_model, 0);"),
    ("label: no owner", "return owner == 0 ? 0 : model_of(m, m.read32(owner + spec_.label, 0));", "return model_of(m, m.read32(owner + spec_.label, 0));"),
    ("label: tag offset", "return cursor == 0 ? 0 : model_of(m, cursor + spec_.tag);", "return cursor == 0 ? 0 : model_of(m, cursor);"),
    ("label: count bound", "if (mats == 0 || spec_.source >= count || count > 16) continue;", "if (mats == 0 || spec_.source >= count) continue;"),
    ("label: source bound", "if (mats == 0 || spec_.source >= count || count > 16) continue;", "if (mats == 0 || count > 16) continue;"),
    ("label: material index", "const uint32_t mat = mats + spec_.source * spec_.stride;", "const uint32_t mat = mats;"),
    ("label: once", "if (rebuilt_.count(model) && rebuilt_[model] == obj) continue;", "if (rebuilt_.count(model)) continue;"),
    ("label: every frame", "if (rebuilt_.count(model) && rebuilt_[model] == obj) continue;", ""),
    ("label: key needed", "if (key == 0) continue;  // not recorded yet", "if (false) continue;  // not recorded yet"),
    ("label: layer key", "const uint32_t key = layer == 0 ? 0 : m.read32(layer + spec_.layer_key, 0);", "const uint32_t key = layer;"),
    ("label: fault counted", "            faults_++;\n", ""),
    ("label: built maps itself", "            if (out == fshp) return out;\n", ""),
    ("label: failed remembered", "        if (failed_.count(fshp)) return 0;\n", ""),
    ("label: forget", "void forget_models() { rebuilt_.clear(); }", "void forget_models() {}"),
    ("label: cut scale", "static_cast<float>(spec_.cut) / 1000.0f", "static_cast<float>(spec_.cut) / 100.0f"),
]

def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    cxx = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("CXX", "clang++")
    if os.environ.get("MUT_LIBS"):
        return run(os.environ["MUT_LIBS"].split(), cxx)
    build = pathlib.Path(sys.argv[1]).resolve()
    ninja = (build / "build.ninja").read_text()
    m = re.search(r"^build nWiiURuntime/player_label_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        # the shared build tree may be configured from a tree without this test: any runtime test links the same
        # libraries (the code under test is header-only)
        m = re.search(r"^build nWiiURuntime/mac_pcore_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M) or \
            re.search(r"^build nWiiURuntime/alarm_fire_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no player_label_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    return run(libs, cxx)


def run(libs, cxx):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="label_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "player_label_test.cpp"), *libs, "-o", str(exe)],
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
        if r.returncode != 0:
            return "build-fail: " + r.stderr.strip().splitlines()[-1][:120] if r.stderr.strip() else "build-fail"
        return "pass" if subprocess.run([str(exe)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                        timeout=60).returncode == 0 else "fail"

    try:
        base = test()
        assert base == "pass", f"the unmutated test must pass first ({base})"
        killed = 0
        missing = 0
        for name, old, new in MUTANTS:
            if old not in original:
                print(f"MISSING  {name}")
                missing += 1
                continue
            hdr.write_text(original.replace(old, new, 1))
            r = test()
            ok = r == "fail"
            killed += ok
            print(f"{'KILLED ' if ok else 'SURVIVED'} {name} ({r})")
            hdr.write_text(original)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print(f"{killed}/{len(MUTANTS) - missing} killed, {missing} missing")
    return 0 if killed == len(MUTANTS) - missing and missing == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
