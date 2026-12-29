#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""Release-default gate (player builds ship with every diagnostic OFF).

Source checks (always): the built-in default tables of runtime/src/yexp/yexp_word_defaults.h, read as a
YEXP_DEV_TOOLS=OFF build sees them, turn on no diagnostic word of runtime/src/yexp/yexp_debug.h and no verify mode;
the boot line's summary() prints "debug=off" for an empty environment and names what is on otherwise (compiled and
run on the host); the log writer stays buffered (no log_flush() outside the fatal / exit paths listed below).
ELF checks (--elf NRO-ELF [--dev] [--nm NM]): every diagnostic-looking word compiled in is in kDiagWords (or is a
known setting), and a default (not --dev) ELF has none of the developer-tool units' functions; --dev expects them.

  tools/swhdbase/test_release_defaults.py [--elf scbl.elf [--dev] [--nm aarch64-none-elf-nm]] [--root TREE]
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

DIAG_PATTERN = re.compile(r"STAT|HITCH|CENSUS|SAMPL|PROF|EVTRACE|VERIFY|SHOT|CAPTURE|LOG|CRASH|HANG|DIAG|TRACE|DUMP|"
                          r"EXPORT|PROBE|STUDY|DEBUG|COUNT|WATCH|DRYRUN|TEST|_FPS$|HUD_LOAD|ROUTE|EXIT_AFTER|REMOTE|"
                          r"NEXT_LOAD|PACK_REQUIRED|UNIMPL")
# words the pattern catches that are settings, not diagnostics (each with its reason)
NOT_DIAG = {
    "WWHD_DK_DEPTH_SAMPLE_BOUND": "renderer setting (depth sampling bound)",
    "YEXP_DYNRES_SAMPLE": "dynamic resolution controller setting",
    "YEXP_ROUTE_FILES": "parameter of YEXP_ROUTE (listed)",
    "YEXP_ROUTE_PACE_US": "parameter of YEXP_ROUTE (listed)",
    "YEXP_HITCH_LINE_MAX": "parameter of YEXP_HITCH_MS (listed)",
    "YEXP_HITCH_LINE_MS": "parameter of YEXP_HITCH_MS (listed)",
    "YEXP_HITCH_THREADS": "parameter of YEXP_HITCH_* (listed)",
    "YEXP_PROF_AFTER_SWAPS": "parameter of YEXP_PROF_AT_* (listed)",
    "YEXP_PROF_S": "parameter of YEXP_PROF_AT_* (listed)",
    "YEXP_PROF_THREADS": "parameter of YEXP_PROF_AT_* (listed)",
    "YEXP_HUD_LOAD_PMU": "parameter of YEXP_HUD_LOAD (listed)",
    "YEXP_SO_DIAG_HIDE": "parameter of YEXP_SO_DIAG (listed)",
    "YEXP_SHADER_CENSUS_MAX": "parameter of YEXP_SHADER_CENSUS (listed)",
    "YEXP_TCENSUS_HI": "parameter of YEXP_TONGUE_PROBE (listed)",
    "YEXP_TCENSUS_LO": "parameter of YEXP_TONGUE_PROBE (listed)",
    "WWHD_SOUND_TRACE_SECONDS": "parameter of WWHD_SOUND_TRACE (listed)",
    "WWHD_WATCH_IF": "parameter of WWHD_WATCH (listed)",
    "WWHD_WATCH_LIMIT": "parameter of WWHD_WATCH (listed)",
    "WWHD_WATCH_R3": "parameter of WWHD_WATCH (listed)",
}
# functions only the developer-tool units define (the stubs file defines the callers' entry points, never these)
DEV_FUNCS = re.compile(r"\b(sampler_main|hitch_main|newest_events_file|route_parse|export_manifest|jprobe_on|tprobe_on|"
                       r"labframes::push|flush_window)\b")
# log_flush() call sites allowed: fatal / trap / unimplemented import / exit / crash / boot stop, and right before a
# deko3d creation that aborts on failure (device, queue, swapchain, memory blocks: boot, or a one-off growth block when a
# frame overflows its ring). None runs per frame. A new call site, or more calls in a file, fails here: review it.
FLUSH_FILES = {"core.cpp": 3, "scbl_main.cpp": 2, "platform/core_switch.cpp": 1, "platform/main_switch.cpp": 1,
               "platform/startup_checks_switch.cpp": 2, "yexp/yexp_exit_switch.cpp": None, "yexp/yexp_main.cpp": 3,
               "gfx/deko/backend.cpp": 6, "gfx/deko/capture.cpp": 1, "gfx/deko/depth_peek_dk.cpp": 1,
               "gfx/deko/drawcpu.cpp": 1, "gfx/deko/memory.cpp": 3, "gfx/deko/surfaces.cpp": 4,
               "platform/debug_switch.cpp": 1, "platform/prepare_graphics_switch.cpp": 1, "scbl/crash_switch.cpp": 1,
               "scbl/heap_check.cpp": 1}


def strip_dev_blocks(text):
    """the header as a YEXP_DEV_TOOLS=0 build sees it: lines inside `#if YEXP_DEV_TOOLS` ... `#endif` dropped"""
    out, skip = [], 0
    for line in text.splitlines():
        s = line.strip()
        if skip:
            if s.startswith("#if"):
                skip += 1
            elif s.startswith("#endif"):
                skip -= 1
            continue
        if re.match(r"#if\s+YEXP_DEV_TOOLS\b", s):
            skip = 1
            continue
        out.append(line)
    return "\n".join(out)


def diag_words(root):
    text = (root / "runtime/src/yexp/yexp_debug.h").read_text()
    block = text[text.index("kDiagWords[] = {"):text.index("};", text.index("kDiagWords[] = {"))]
    vblock = text[text.index("kVerifyWords[] = {"):text.index("};", text.index("kVerifyWords[] = {"))]
    return re.findall(r'"([A-Z0-9_]+)"', block), re.findall(r'"([A-Z0-9_]+)"', vblock)


def default_rows(root):
    text = strip_dev_blocks((root / "runtime/src/yexp/yexp_word_defaults.h").read_text())
    return re.findall(r'\{\s*"([A-Z0-9_]+)"\s*,\s*"([^"]*)"\s*\}', text) + \
        [(m, v) for m, v in re.findall(r'\{\s*(k[A-Za-z]+Word)\s*,\s*"([^"]*)"\s*\}', text)]


def check_source(root):
    fails = []
    diag, verify = diag_words(root)
    if len(set(diag)) != len(diag):
        fails.append("kDiagWords has duplicates")
    for key, value in default_rows(root):
        if key in diag and value not in ("", "0"):
            fails.append(f"built-in default turns a diagnostic on: {key}={value}")
        if key in verify and value == "2":
            fails.append(f"built-in default asks a verify mode: {key}=2")
    src = root / "runtime/src"
    for path in sorted(src.rglob("*.cpp")):
        rel = path.relative_to(src).as_posix()
        n = len(re.findall(r"\blog_flush\(\);", path.read_text(errors="replace")))
        if not n:
            continue
        if rel not in FLUSH_FILES:
            fails.append(f"log_flush() in {rel} ({n}x): the log is buffered; flush only on fatal/exit paths")
        elif FLUSH_FILES[rel] is not None and n > FLUSH_FILES[rel]:
            fails.append(f"log_flush() in {rel}: {n} calls, allowed {FLUSH_FILES[rel]}")
    return fails


SUMMARY_TEST = r'''
#include "yexp_debug.h"
#include <cstdio>
#include <map>
#include <string>
int main() {
    int bad = 0;
    auto run = [](std::map<std::string, std::string> e) {
        return yexpdebug::summary([&](const char* k) -> const char* { auto it = e.find(k); return it == e.end() ? nullptr : it->second.c_str(); });
    };
    auto expect = [&](const std::string& got, const char* want) { if (got != want) { std::printf("got '%s' want '%s'\n", got.c_str(), want); bad++; } };
    expect(run({}), "debug=off");
    expect(run({{"YEXP_STATS", "0"}, {"YEXP_SO_AOT", "1"}, {"WWHD_FPS", ""}}), "debug=off");
    expect(run({{"YEXP_STATS", "1"}}), "debug=on: YEXP_STATS=1");
    expect(run({{"YEXP_SO_AOT", "2"}, {"WWHD_FPS", "1"}}), "debug=on: WWHD_FPS=1,YEXP_SO_AOT=2");
    expect(run({{"YEXP_ROUTE", "sdmc:/r.txt"}}), "debug=on: YEXP_ROUTE=sdmc:/r.txt");
    return bad ? 1 : 0;
}
'''


def check_summary(root):
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "t.cpp"
        src.write_text(SUMMARY_TEST)
        exe = Path(tmp) / "t"
        cxx = os.environ.get("CXX", "c++")
        r = subprocess.run([cxx, "-std=c++20", "-Wall", "-Werror", "-I", str(root / "runtime/src/yexp"), str(src), "-o", str(exe)],
                           capture_output=True, text=True)
        if r.returncode:
            return [f"summary test does not build: {r.stderr[:400]}"]
        r = subprocess.run([str(exe)], capture_output=True, text=True)
        return [] if r.returncode == 0 else [f"summary(): {r.stdout.strip()}"]


def check_elf(root, elf, dev, nm):
    fails = []
    diag, _ = diag_words(root)
    data = Path(elf).read_bytes()
    words = set(m.decode() for m in re.findall(rb"(?<![A-Z0-9_])((?:YEXP|WWHD|SCBL|PMCS)_[A-Z0-9_]+)(?=\x00)", data))
    for w in sorted(words):
        if DIAG_PATTERN.search(w) and w not in diag and w not in NOT_DIAG:
            fails.append(f"diagnostic-looking word compiled in but not in kDiagWords (or NOT_DIAG): {w}")
    out = subprocess.run([nm, "-C", elf], capture_output=True, text=True, check=True).stdout
    found = sorted(set(DEV_FUNCS.findall(out)))
    if dev and not found:
        fails.append("--dev: no developer-tool function in the ELF (built with YEXP_DEV_TOOLS=OFF?)")
    if not dev and found:
        fails.append(f"default build has developer-tool functions: {', '.join(found)}")
    return fails


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[2])
    ap.add_argument("--elf")
    ap.add_argument("--dev", action="store_true")
    ap.add_argument("--nm", default=os.environ.get("NM", "nm"))
    a = ap.parse_args()
    fails = check_source(a.root) + check_summary(a.root)
    if a.elf:
        fails += check_elf(a.root, a.elf, a.dev, a.nm)
    for f in fails:
        print("FAIL", f)
    print(f"release defaults: {'FAIL' if fails else 'PASS'} ({len(fails)} finding(s))")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
