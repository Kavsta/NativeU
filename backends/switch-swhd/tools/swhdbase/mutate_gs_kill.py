#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gskill) MPL-2.0. Mutation check of tools/swhdbase/test_gs_kill.sh: each mutation breaks one rule of the
# decompiler's KILL* instructions or geometry-shader cuts in a scratch copy of the sources (this tree is never
# touched, nothing is committed); the test must fail for every one. Usage: tools/swhdbase/mutate_gs_kill.py  (JOBS=n)
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LATTE = "runtime/third_party/cemu/Cafe/HW/Latte/"
DEC = LATTE + "LegacyShaderDecompiler/LatteDecompiler.cpp"
ANA = LATTE + "LegacyShaderDecompiler/LatteDecompilerAnalyzer.cpp"
EMIT = LATTE + "LegacyShaderDecompiler/LatteDecompilerEmitGLSL.cpp"
INST = LATTE + "LegacyShaderDecompiler/LatteDecompilerInstructions.h"
ASM = LATTE + "Core/LatteShaderAssembly.h"
KILL = "case ALU_OP2_INST_%s: compare = \"%s\"; operandType = LATTE_DECOMPILER_DTYPE_%s; return true;"

def kill(op, cmp, typ, cmp2, typ2):
    return (op.lower() + " " + (cmp2 if cmp2 != cmp else typ2).strip(), EMIT, KILL % (op, cmp, typ), KILL % (op, cmp2, typ2))

MUTATIONS = [
    kill("KILLE", " == ", "FLOAT", " != ", "FLOAT"),
    kill("KILLGT", " > ", "FLOAT", " >= ", "FLOAT"),
    kill("KILLGE", " >= ", "FLOAT", " > ", "FLOAT"),
    kill("KILLNE", " != ", "FLOAT", " == ", "FLOAT"),
    kill("KILLGT_UINT", " > ", "UNSIGNED_INT", " >= ", "UNSIGNED_INT"),
    kill("KILLGT_UINT", " > ", "UNSIGNED_INT", " > ", "SIGNED_INT"),
    kill("KILLGE_UINT", " >= ", "UNSIGNED_INT", " > ", "UNSIGNED_INT"),
    kill("KILLGE_UINT", " >= ", "UNSIGNED_INT", " >= ", "SIGNED_INT"),
    kill("KILLE_INT", " == ", "SIGNED_INT", " != ", "SIGNED_INT"),
    kill("KILLGT_INT", " > ", "SIGNED_INT", " >= ", "SIGNED_INT"),
    kill("KILLGE_INT", " >= ", "SIGNED_INT", " > ", "SIGNED_INT"),
    kill("KILLGE_INT", " >= ", "SIGNED_INT", " >= ", "UNSIGNED_INT"),
    kill("KILLNE_INT", " != ", "SIGNED_INT", " == ", "SIGNED_INT"),
    ("killne number", INST, "ALU_OP2_INST_KILLNE			(0x02F)", "ALU_OP2_INST_KILLNE			(0x04A)"),
    ("killgt_uint number", INST, "ALU_OP2_INST_KILLGT_UINT	(0x040)", "ALU_OP2_INST_KILLGT_UINT	(0x04A)"),
    ("killge_uint number", INST, "ALU_OP2_INST_KILLGE_UINT	(0x041)", "ALU_OP2_INST_KILLGE_UINT	(0x04A)"),
    ("killge_int number", INST, "ALU_OP2_INST_KILLGE_INT		(0x048)", "ALU_OP2_INST_KILLGE_INT		(0x04A)"),
    ("gs discards", EMIT, "ShaderType::Geometry ? \") return;\" : \") discard;\"", "ShaderType::Geometry ? \") discard;\" : \") discard;\""),
    ("ps returns", EMIT, "ShaderType::Geometry ? \") return;\" : \") discard;\"", "ShaderType::Geometry ? \") return;\" : \") return;\""),
    ("uint kills are float", ANA, "		case ALU_OP2_INST_KILLGT_UINT:\n		case ALU_OP2_INST_KILLGE_UINT:\n", ""),
    ("killge_int is float", ANA, "		case ALU_OP2_INST_KILLGE_INT:\n", ""),
    ("cut not parsed", DEC, " || cf_inst23_7 == GPU7_CF_INST_CUT_VERTEX)", ")"),
    ("emit-cut not parsed", DEC, " || cf_inst23_7 == GPU7_CF_INST_EMIT_CUT_VERTEX", ""),
    ("cut number", ASM, "GPU7_CF_INST_CUT_VERTEX			(0x17)", "GPU7_CF_INST_CUT_VERTEX			(0x18)"),
    ("a cut counts as an emit", ANA, "if (cfInstruction.type != GPU7_CF_INST_CUT_VERTEX)", "if (true)"),
    ("emit-cut does not cut", EMIT, "if (cfInstruction->type == GPU7_CF_INST_EMIT_CUT_VERTEX)", "if (false)"),
    ("every emit cuts", EMIT, "if (cfInstruction->type == GPU7_CF_INST_EMIT_CUT_VERTEX)", "if (true)"),
    ("cut emits nothing", EMIT, "	else if (cfInstruction->type == GPU7_CF_INST_CUT_VERTEX)", "	else if (false)"),
    ("emit-cut not emitted", EMIT, " || cfInstruction->type == GPU7_CF_INST_EMIT_CUT_VERTEX )", " )"),
]

def main():
    tmp = tempfile.mkdtemp(prefix="gs_kill_mut_")
    try:
        for d in ("runtime/src", "runtime/third_party", "runtime/tools", "tools/switch/dksh_cache", "tools/swhdbase"):
            shutil.copytree(os.path.join(ROOT, d), os.path.join(tmp, d), symlinks=True)
        env = dict(os.environ, BUILD_DIR=os.path.join(tmp, "build"))
        def run():
            r = subprocess.run([os.path.join(tmp, "tools/swhdbase/test_gs_kill.sh")], env=env, capture_output=True, text=True)
            return r.returncode, r.stdout + r.stderr
        code, out = run()
        if code:
            print(out); sys.exit("the unchanged sources fail")
        killed = 0
        for name, path, old, new in MUTATIONS:
            path = os.path.join(tmp, path)
            with open(path, newline="") as f: text = f.read()
            if "\r\n" in text: old, new = old.replace("\n", "\r\n"), new.replace("\n", "\r\n")
            if text.count(old) != 1: sys.exit(f"{name}: the pattern is there {text.count(old)} times")
            with open(path, "w", newline="") as f: f.write(text.replace(old, new))
            code, out = run()
            with open(path, "w", newline="") as f: f.write(text)
            ok = code != 0 and "FAIL: " in out  # (killed by the test, not by a build error)
            killed += ok
            print(("killed   " if ok else "SURVIVED " if code == 0 else "NO BUILD ") + name, flush=True)
        print(f"{killed}/{len(MUTATIONS)} killed")
        sys.exit(killed != len(MUTATIONS))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

if __name__ == "__main__":
    main()
