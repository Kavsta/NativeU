#!/usr/bin/env python3
"""yoshi3p-laneA: mutants of runtime/player_trace.h; each must make player_trace_test fail.

  mutate_player_trace.py BUILD_TOOLS_DIR [CXX]
  MUT_LIBS="a.o b.a" mutate_player_trace.py - [CXX]     (link these instead of a build tree's libraries)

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
REL = "runtime/player_trace.h"

MUTANTS = [
    ("default paths", 'if (text.empty()) text = "A0:f,A4:f,A8:f";', 'if (text.empty()) text = "A0:f,A4:f";'),
    ("kind not checked", 'if (k != "f" && k != "b" && k != "x") throw', 'if (false) throw'),
    ("kind dropped", "            p.kind = k[0];\n", ""),
    ("colon kept", "            item = item.substr(0, colon);\n", ""),
    ("hex base", "std::strtoul(tmp.c_str(), &end, 16);", "std::strtoul(tmp.c_str(), &end, 10);"),
    ("empty element ok", "if (tmp.empty() || end == nullptr", "if (end == nullptr"),
    ("trailing junk ok", "|| *end != '\\0' ||", "||"),
    ("32-bit range", "|| v > 0xFFFFFFFFul)", ")"),
    ("one element only", "item = more ? item.substr(gt + 1) : std::string_view{};", "item = std::string_view{}; more = false;"),
    ("no pointer follow", "base = memory.read32(base + p.offsets[i], 0);", "base = base + p.offsets[i];"),
    ("null pointer read", '            if (base == 0) return "?";\n', ""),
    ("last offset", "const uint32_t at = base + p.offsets.back();", "const uint32_t at = base + p.offsets.front();"),
    ("byte as word", "if (p.kind == 'b') {", "if (false) {"),
    ("float as hex", "if (p.kind == 'f') {", "if (false) {"),
    ("fault not caught", '    } catch (const GuestFault&) {\n        return "?";\n    }\n    return buf;', '    } catch (const GuestFault&) {\n        throw;\n    }\n    return buf;'),
    ("missing body", "out += '-';", "out += '?';"),
    ("field separator", "if (k) out += ',';", "if (k) out += ';';"),
    ("player number", "out += static_cast<char>('1' + i);", "out += static_cast<char>('0' + i);"),
    ("interval negative", "return v > 0 ? static_cast<uint32_t>(v) : 0;", "return static_cast<uint32_t>(v);"),
    ("interval null", "if (env == nullptr) return 0;", "if (env == nullptr) return 1;"),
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
        r = subprocess.run([cxx, *flags, str(HERE / "player_trace_test.cpp"), *libs, "-o", str(exe)],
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
