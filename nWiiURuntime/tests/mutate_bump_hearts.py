#!/usr/bin/env python3
"""yoshi3p-laneA: mutants of runtime/bump_hearts.h; each must make bump_hearts_test fail.

  mutate_bump_hearts.py BUILD_TOOLS_DIR [CXX]
  MUT_LIBS="a.o b.a" mutate_bump_hearts.py - [CXX]     (link these instead of a build tree's libraries)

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
REL = "runtime/bump_hearts.h"

MUTANTS = [
    # (no "no '='" mutant: without the check such an item still fails the hex or the key check - equivalent)
    ("hex base", "std::strtoul(value.c_str(), &end, 16);", "std::strtoul(value.c_str(), &end, 10);"),
    ("empty value ok", "if (value.empty() || end == nullptr", "if (end == nullptr"),
    ("junk ok", "|| *end != '\\0' ||", "||"),
    ("32-bit ok", "|| v > 0xFFFFFFFFul)", ")"),
    ("ctrl key dropped", "if (key == \"ctrl\") s.ctrl = v;", "if (key == \"ctrl\") {}"),
    ("counter key dropped", "else if (key == \"counter\") s.counter = v;", "else if (key == \"counter\") {}"),
    ("max key dropped", "else if (key == \"max\") s.max = v;", "else if (key == \"max\") {}"),
    ("unknown key ok", 'else throw std::runtime_error("bump hearts: unknown key " + key);', ""),
    ("empty item throws", "if (item.empty()) continue;", ""),
    ("spec not required", "if (s.ctrl == 0 || s.counter == 0 || s.max == 0)", "if (false)"),
    ("max not required", "if (s.ctrl == 0 || s.counter == 0 || s.max == 0)", "if (s.ctrl == 0 || s.counter == 0)"),
    ("thr not replaced", "            s.thresholds.clear();\n", ""),
    ("thr one only", "more = plus != std::string_view::npos;", "more = false;"),
    ("thr text sep", 'out.empty() ? "" : " ", a, memory', 'out.empty() ? "" : ",", a, memory'),
    ("thr fault", '            std::snprintf(buf, sizeof buf, "%s%08X=?", out.empty() ? "" : " ", a);', '            throw;'),
    ("unset suppresses", "if (env == nullptr) return false;", "if (env == nullptr) return true;"),
    ("off word", 'return v == "off" ||', 'return v == "of" ||'),
    ("zero word", '|| v == "0" ||', '|| v == "00" ||'),
    ("missing body read", "        if (body == 0) continue;\n", ""),
    ("null ctrl written", "            if (ctrl == 0) continue;\n", ""),
    ("zero counted", "            if (v == 0) continue;\n", ""),
    ("max exclusive", "if (v > spec.max) {", "if (v >= spec.max) {"),
    ("odd written", "                ++r.odd;\n                continue;\n", "                ++r.odd;\n"),
    ("odd not counted", "                ++r.odd;\n", ""),
    ("no write", "            memory.write32(at, 0, 0);\n", ""),
    ("wrong word", "memory.write32(at, 0, 0);", "memory.write32(at + 4, 0, 0);"),
    ("not counted", "            ++r.cleared;\n", ""),
    ("counted before write", "            memory.write32(at, 0, 0);\n            ++r.cleared;", "            ++r.cleared;\n            memory.write32(at, 0, 0);"),
    ("fault escapes", "        } catch (...) {  // never throw into the game thread\n        }", "        } catch (const std::bad_alloc&) {\n        }"),
    ("first body only", "    for (const uint32_t body : bodies) {", "    for (const uint32_t body : {bodies[0]}) {"),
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
    m = re.search(r"^build nWiiURuntime/player_trace_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        # the shared build tree may be configured from a tree without this test: any runtime test links the same
        # libraries (the code under test is header-only)
        m = re.search(r"^build nWiiURuntime/mac_pcore_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M) or \
            re.search(r"^build nWiiURuntime/alarm_fire_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no player_trace_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    return run(libs, cxx)


def run(libs, cxx):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="trace_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "bump_hearts_test.cpp"), *libs, "-o", str(exe)],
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
