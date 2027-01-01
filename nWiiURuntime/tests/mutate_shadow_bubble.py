#!/usr/bin/env python3
"""yoshi3p lane B: mutants of runtime/shadow_bubble.h; each must make shadow_bubble_test fail.

  mutate_shadow_bubble.py BUILD_TOOLS_DIR [CXX]
  MUT_LIBS="a.o b.a" mutate_shadow_bubble.py - [CXX]     (link these instead of a build tree's libraries)

Same method as mutate_player_label.py: the header is mutated in a private copy of the include tree, only the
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
REL = "runtime/shadow_bubble.h"

MUTANTS = [
    ("parse: empty value", "if (v.empty()) throw std::runtime_error(\"bubble spec: empty value for \"", "if (false) throw std::runtime_error(\"bubble spec: empty value for \""),
    ("parse: negative ok", "|| n > 0xFFFFFFFFul || tmp[0] == '-')", "|| n > 0xFFFFFFFFul)"),
    ("parse: act range", "if (a > 255) throw", "if (a > 256) throw"),
    ("parse: acts first only", "            v = v.substr(plus + 1);\n", "            break;\n"),
    ("parse: calm into skip", "if (k == \"calm\") { acts(k, v, s.calm); continue; }", "if (k == \"calm\") { acts(k, v, s.skip); continue; }"),
    ("parse: skip ignored", "if (k == \"skip\") { acts(k, v, s.skip); continue; }", "if (k == \"skip\") { continue; }"),
    ("parse: out hex", "{\"out\", &Spec::out, 256, 10}", "{\"out\", &Spec::out, 256, 16}"),
    ("parse: out optional", "{\"out\", &Spec::out, 256, 10}", "{\"out\", &Spec::out, 0, 10}"),
    ("parse: retry hex", "{\"retry\", &Spec::retry, 0, 10}", "{\"retry\", &Spec::retry, 0, 16}"),
    ("parse: unknown ok", "if (!known) throw std::runtime_error(\"bubble spec: unknown key \" + std::string(k));", ""),
    ("parse: seen", "if (seen != 511)", "if (seen < 255)"),
    ("parse: zero bubble", "if (s.bubble == 0 || s.act == 0) throw", "if (s.act == 0) throw"),
    ("parse: zero view", "if (s.view == 0) throw", "if (false) throw"),
    ("parse: nplanes high", "s.nplanes > 8) throw", "s.nplanes > 9) throw"),
    ("parse: nplanes zero", "if (s.nplanes == 0 || s.nplanes > 8)", "if (s.nplanes > 8)"),
    ("parse: retry zero", "if (s.retry == 0) throw", "if (false) throw"),
    ("enabled: 0 on", "return env == nullptr || std::strtol(env, nullptr, 10) != 0;", "return true;"),
    ("enabled: default off", "return env == nullptr || std::strtol(env, nullptr, 10) != 0;", "return env != nullptr && std::strtol(env, nullptr, 10) != 0;"),
    ("screen: camera check", "if (camera == 0) return Screen::unknown;", ""),
    ("screen: NaN pos on", "if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return Screen::off;", ""),
    ("screen: NaN plane", "if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz) || !std::isfinite(d)) return Screen::unknown;", ""),
    ("screen: unset plane counts", "if (nx == 0.0f && ny == 0.0f && nz == 0.0f) continue;", ""),
    ("screen: plane stride", "const uint32_t pl = camera + spec_.planes + 16 * k;", "const uint32_t pl = camera + spec_.planes + 12 * k;"),
    ("screen: y term", "nx * p[0] + ny * p[1] + nz * p[2] + d", "nx * p[0] + nz * p[2] + d"),
    ("screen: x term", "nx * p[0] + ny * p[1] + nz * p[2] + d", "ny * p[1] + nz * p[2] + d"),
    ("screen: no d", "nx * p[0] + ny * p[1] + nz * p[2] + d", "nx * p[0] + ny * p[1] + nz * p[2]"),
    ("screen: no margin", "< -static_cast<float>(spec_.margin)) return Screen::off;", "< 0.0f) return Screen::off;"),
    ("screen: margin sign", "< -static_cast<float>(spec_.margin)) return Screen::off;", "< static_cast<float>(spec_.margin)) return Screen::off;"),
    ("screen: any", "return any ? Screen::on : Screen::unknown;", "return Screen::on;"),
    ("screen: last plane", "for (uint32_t k = 0; k < spec_.nplanes; ++k) {", "for (uint32_t k = 0; k + 1 < spec_.nplanes; ++k) {"),
    ("step: body change keeps", "            count_ = wait_ = calm_ = 0;\n", "            calm_ = 0;\n"),
    ("step: wait not counted", "if (wait_ > 0) --wait_;", ""),
    ("step: calm ignored", "if (act < 256 && (spec_.calm.test(act) || spec_.skip.test(act))) {", "if (act < 256 && spec_.skip.test(act)) {"),
    ("step: skip ignored", "if (act < 256 && (spec_.calm.test(act) || spec_.skip.test(act))) {", "if (act < 256 && spec_.calm.test(act)) {"),
    ("step: calm keeps count", "            count_ = 0;\n            if (calm_ < 0xFFFFFFFFu) ++calm_;", "            if (calm_ < 0xFFFFFFFFu) ++calm_;"),
    ("step: calm no hold", "f.hold_leash = calm_ <= spec_.calm_cap;", "f.hold_leash = false;"),
    ("step: on keeps count", "        } else if (f.screen == Screen::on) {\n            count_ = 0;\n        }", "        }"),
    ("step: unknown resets", "        } else if (f.screen == Screen::on) {", "        } else if (f.screen != Screen::off) {"),
    ("step: unknown frozen", "            ++count_;  // unknown while waiting", "            (void)0;  // unknown while waiting"),
    ("step: call without view", "if (f.screen != Screen::off || count_ < spec_.out", "if (count_ < spec_.out"),
    ("step: calm cap off", "f.hold_leash = calm_ <= spec_.calm_cap;", "f.hold_leash = true;"),
    ("step: calm cap early", "f.hold_leash = calm_ <= spec_.calm_cap;", "f.hold_leash = calm_ < spec_.calm_cap;"),
    ("step: calm not reset", "        calm_ = 0;\n        if (settle) {", "        if (settle) {"),
    ("step: level ignored", "if (body != body_ || level != level_) {", "if (body != body_) {"),
    ("parse: calm_cap hex", "{\"calm_cap\", &Spec::calm_cap, 0, 10}", "{\"calm_cap\", &Spec::calm_cap, 0, 16}"),
    ("not_taken: keeps wait", "            wait_ = 0;\n            --bubbles_;", "            --bubbles_;"),
    ("not_taken: keeps count", "            wait_ = 0;\n            --bubbles_;", "            wait_ = 0;"),
    ("not_taken: underflow", "if (wait_ != 0 && bubbles_ > 0) {", "if (bubbles_ > 0) {"),
    ("step: grace off", "f.hold_leash = count_ < static_cast<uint64_t>(spec_.out) + spec_.grace;", "f.hold_leash = count_ < static_cast<uint64_t>(spec_.out);"),
    ("step: hold forever", "f.hold_leash = count_ < static_cast<uint64_t>(spec_.out) + spec_.grace;", "f.hold_leash = true;"),
    ("step: out early", "|| count_ < spec_.out || wait_ > 0", "|| count_ + 1 < spec_.out || wait_ > 0"),
    ("step: out late", "|| count_ < spec_.out || wait_ > 0", "|| count_ <= spec_.out || wait_ > 0"),
    ("step: no wait", "|| count_ < spec_.out || wait_ > 0 || ctrl == 0", "|| count_ < spec_.out || ctrl == 0"),
    ("step: act range", "|| ctrl == 0 || act >= 256) return f;", "|| ctrl == 0) return f;"),
    ("step: ride ignored", "            if (riding) return f;  // transformed", "            if (false) return f;  // transformed"),
    ("step: ride fault not riding", "            bool riding = true;  // unreadable", "            bool riding = false;  // unreadable"),
    ("step: on screen free", "            f.hold_leash = f.screen == Screen::on;", "            f.hold_leash = false;"),
    ("step: unknown held", "            f.hold_leash = f.screen == Screen::on;", "            f.hold_leash = f.screen != Screen::off;"),
    ("step: no fn check", "        if (fn == 0) return f;\n", ""),
    ("step: arg", "f.call_a1 = spec_.bubble_arg;", "f.call_a1 = 0;"),
    ("step: a0 body", "f.call_a0 = ctrl;", "f.call_a0 = body;"),
    ("step: retry off by one", "wait_ = spec_.retry;", "wait_ = spec_.retry + 1;"),
    ("step: count saturate", "if (count_ < 0xFFFFFFFFu) ++count_;", "count_ += 2;"),
    ("reset: drops counter", "        const uint64_t b = bubbles_;\n        *this = Bubble(spec_);\n        bubbles_ = b;", "        *this = Bubble(spec_);"),
    ("reset: keeps count", "        *this = Bubble(spec_);\n        bubbles_ = b;", "        bubbles_ = b;"),
    ("count: not counted", "        ++bubbles_;\n", ""),
    ("int: calm_act takes skip", "return act < 256 && spec_.calm.test(act); }", "return act < 256 && (spec_.calm.test(act) || spec_.skip.test(act)); }"),
    ("int: calm_act never", "return act < 256 && spec_.calm.test(act); }", "return false; }"),
    ("int: settle ignored", "        if (settle) {  // the START", "        if (false) {  // the START"),
    ("int: settle keeps the count", "        if (settle) {  // the START camera frames P1 + P2 only: not off screen yet\n            count_ = 0;\n", "        if (settle) {  // the START camera frames P1 + P2 only: not off screen yet\n"),
    ("int: settle frees the leash", "            f.screen = Screen::on;\n            f.hold_leash = true;\n", "            f.screen = Screen::on;\n"),
    # reviewfix 01-01: calm_body (the source's egg / revive acts)
    ("calm_body: never", "return calm_act(memory.read32(ctrl + spec_.act, 0));", "return false;"),
    ("calm_body: skip acts too", "return calm_act(memory.read32(ctrl + spec_.act, 0));",
     "return memory.read32(ctrl + spec_.act, 0) < 256 && (spec_.calm.test(memory.read32(ctrl + spec_.act, 0)) || spec_.skip.test(memory.read32(ctrl + spec_.act, 0)));"),
    ("calm_body: any act", "return calm_act(memory.read32(ctrl + spec_.act, 0));", "return memory.read32(ctrl + spec_.act, 0) != 0;"),
    ("calm_body: fault is calm", "            return calm_act(memory.read32(ctrl + spec_.act, 0));\n        } catch (const GuestFault&) {\n            return false;",
     "            return calm_act(memory.read32(ctrl + spec_.act, 0));\n        } catch (const GuestFault&) {\n            return true;"),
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
    m = re.search(r"^build nWiiURuntime/shadow_bubble_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        # the shared build tree may be configured from a tree without this test: any runtime test links the same
        # libraries (the code under test is header-only)
        m = re.search(r"^build nWiiURuntime/mac_pcore_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M) or \
            re.search(r"^build nWiiURuntime/alarm_fire_test:.*?\n(?:  .*\n)*?  LINK_LIBRARIES = (.*)\n", ninja, re.M)
    if not m:
        print("no shadow_bubble_test link rule in build.ninja")
        return 2
    libs = []
    for x in m.group(1).split():
        framework = bool(libs) and libs[-1] in ("-framework", "-weak_framework")
        libs.append(x if framework or x.startswith(("/", "-")) else str(build / x))
    return run(libs, cxx)


def run(libs, cxx):
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="bubble_mut_"))
    inc = tmp / "include"
    shutil.copytree(RT / "include", inc)
    hdr = inc / REL
    original = hdr.read_text()
    exe = tmp / "t"
    flags = ["-std=c++20", "-O1", f"-I{inc}", f"-I{RT.parent / 'nWiiUAnalyzer/include'}",
             f"-I{RT.parent / 'nWiiUAnalyzer/tests'}", f"-I{RT / 'tests'}", "-I/opt/homebrew/include"]

    def test():
        r = subprocess.run([cxx, *flags, str(HERE / "shadow_bubble_test.cpp"), *libs, "-o", str(exe)],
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
