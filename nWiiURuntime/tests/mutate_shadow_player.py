#!/usr/bin/env python3
"""yoshi3p: mutants of runtime/shadow_player.h; each must make shadow_player_test fail.

  mutate_shadow_player.py BUILD_TOOLS_DIR [CXX]

The header is mutated in a private copy of the include tree (the repo is never written); only the
test TU is compiled per mutant and linked against BUILD_TOOLS_DIR's existing libraries (the shadow
code is header-only, so the libraries hold no copy of it). The link line is read from
BUILD_TOOLS_DIR/build.ninja.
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
REL = "runtime/shadow_player.h"

MUTANTS = [
    ("parse: required mask", "if (seen != 127)", "if (seen != 63)"),
    ("parse: channel bound", "if (s.channel > 3)", "if (s.channel > 4)"),
    ("parse: join needs slot", "if (s.join != 0 && (s.slot_bytes == 0 || s.slot == 0))", "if (false)"),
    ("parse: slot words", "(s.slot_bytes % 4) != 0", "false"),
    ("scan: active flag", "!= 1) continue;", "== 7) continue;"),
    ("pick: own channel", "if ((connected >> spec_.channel) & 1u && pref != source_device) return pref;",
     "if ((connected >> spec_.channel) & 1u) return pref;"),
    ("pick: other channel", "if (((connected >> c) & 1u) && c + 1 != source_device) return c + 1;",
     "if (((connected >> c) & 1u)) return c + 1;"),
    ("device not re-asserted", "memory.write32(f.bodies.shadow + spec_.device, f.device, 0);\n", ""),
    ("no partner each frame", "                set_partner(memory, f.bodies.shadow, f.bodies.first);\n", ""),
    ("no start delay", "|| source_age_ < spec_.start_delay", ""),
    ("age not reset", "            source_age_ = 0;\n        } else", "        } else"),
    ("no delay", "if (++wait_ < need) return f;", "++wait_;"),
    ("no backoff", "spec_.delay << (fails_ < 5 ? fails_ : 5)", "spec_.delay"),
    ("call_failed keeps pending", "        pending_ = false;\n        ++fails_;\n    }", "        ++fails_;\n    }"),
    ("call_failed no restore", "        if (saved_.armed) {\n            finish_join(memory);\n        }", ""),
    ("reset keeps pending", "*this = Shadow(spec);", "(void)spec;"),
    ("away: source device forgotten", "f.bodies.source != 0 ? f.bodies.source_device : last_source_device_", "f.bodies.source_device"),
    ("refused join stays pending", "            if (saved_.count == 0) {\n                pending_ = false;", "            if (saved_.count == 0) {\n"),
    ("count guard", "<= spec_.source", "< spec_.source"),
    ("pending ignored", "if (pending_ || f.device == 0", "if (f.device == 0"),
    ("after_spawn keeps count", "if (n > 0) memory.write32(stage + spec_.count, n - 1, 0);", ""),
    ("after_spawn no device", "            memory.write32(player + spec_.device, spawn_device_, 0);\n            set_partner(memory, player, spawn_partner_);  // before",
     "            set_partner(memory, player, spawn_partner_);  // before"),
    ("after_spawn no partner", "set_partner(memory, player, spawn_partner_);", "(void)spawn_partner_;"),
    ("no place", "            place_due_ = player;\n", "            activate_due_ = player;\n"),
    ("place skips activate", "                        activate_due_ = f.bodies.shadow;\n                        return f;",
     "                        return f;"),
    ("place to the shadow", "f.call_a1 = f.bodies.first + spec_.pos;", "f.call_a1 = f.bodies.shadow + spec_.pos;"),
    ("leash x only", "for (uint32_t i = 0; i < 2; ++i) {\n            const float s", "for (uint32_t i = 0; i < 1; ++i) {\n            const float s"),
    ("leash one side", "&& d >= -static_cast<float>(spec_.leash)", ""),
    ("leash NaN ok", "if (!(d <= static_cast<float>(spec_.leash) && d >= -static_cast<float>(spec_.leash))) return true;",
     "if (d > static_cast<float>(spec_.leash) || d < -static_cast<float>(spec_.leash)) return true;"),
    ("no cooldown", "cooldown_ = 60;", "cooldown_ = 0;"),
    ("activate repeats", "                    activate_due_ = 0;\n                    f.call_fn = spec_.activate;", "                    f.call_fn = spec_.activate;"),
    ("join: number not hidden", "memory.write32(b.source + spec_.number, kHidden, 0);", ""),
    ("join: count not lowered", "memory.write32(stage + spec_.count, saved_.count - 1, 0);", ""),
    ("join: slot not restored", "                memory.write32(saved_.stage + spec_.slot + 4 * i, saved_.slot[i], 0);", "                (void)i;"),
    ("join: partners not restored", "                    memory.write32(saved_.source + spec_.partner + 4 * w, saved_.source_partner[w], 0);", "                    (void)w;"),
    ("join: finish twice", "        if (!saved_.armed) return 0;\n        saved_.armed = false;", "        saved_.armed = false;"),
]


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    build = pathlib.Path(sys.argv[1]).resolve()
    cxx = sys.argv[2] if len(sys.argv) > 2 else os.environ.get("CXX", "clang++")
    ninja = (build / "build.ninja").read_text()
    m = re.search(r"^build nWiiURuntime/shadow_player_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no shadow_player_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="shadow_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "shadow_player_test.cpp"), *libs, "-o", str(exe)],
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
