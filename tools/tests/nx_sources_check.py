#!/usr/bin/env python3
"""Every source of the host runtime must be in platform/switch/CMakeLists.txt, or be allowlisted with a reason.

The host build and ctest use their own source list, so a new runtime file missing from the NX list only showed up at
the NRO link, ~30 min into a Switch build (best23: machine_exit_fast.cpp).

Host side: every .cpp/.c/.S/.s/.mm file on disk in SOURCE_DIRS. NX side: only the files named inside add_library,
add_executable, target_sources and nwiiu_nx_nro calls (a set_source_files_properties mention compiles nothing).
"""
import re
import sys
from pathlib import Path

SOURCE_DIRS = ("nWiiURuntime/src", "nWiiURuntime/third_party/lzma920", "nWiiUAnalyzer/src")
SUFFIXES = {".cpp", ".c", ".S", ".s", ".mm"}
NX_LIST = "platform/switch/CMakeLists.txt"
ALLOWLIST = "tools/tests/nx_sources_allow.txt"


def nx_sources(text):
    text = re.sub(r"#.*", "", text)
    variables = {"NU": ""}
    for name, value in re.findall(r"\bset\(\s*(\w+)\s+([^()]*)\)", text):
        variables.setdefault(name, value.strip())

    def expand(part):
        for _ in range(4):
            part = re.sub(r"\$\{(\w+)\}", lambda m: variables.get(m[1], m[0]), part)
        return part

    found = set()
    for body in re.findall(r"\b(?:add_library|add_executable|target_sources|nwiiu_nx_nro)\(([^()]*)\)", text):
        for word in body.split():
            for path in expand(word).split():
                found.add(path.lstrip("/"))
    return found


def check(root):
    root = Path(root)
    host = {p.relative_to(root).as_posix() for d in SOURCE_DIRS for p in (root / d).rglob("*") if p.suffix in SUFFIXES}
    nx = nx_sources((root / NX_LIST).read_text())
    errors, allowed = [], set()
    for number, line in enumerate((root / ALLOWLIST).read_text().splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        path, _, reason = line.strip().partition(" ")
        allowed.add(path)
        if not reason.strip():
            errors.append(f"{ALLOWLIST}:{number}: {path} has no reason")
        if path not in host:
            errors.append(f"{ALLOWLIST}:{number}: {path} is not a source file (stale entry)")
        elif path in nx:
            errors.append(f"{ALLOWLIST}:{number}: {path} is in {NX_LIST} (stale entry)")
    errors += [f"{path}: built on the host but missing from {NX_LIST} (add it, or to {ALLOWLIST} with a reason)"
               for path in sorted(host - nx - allowed)]
    if not host:
        errors.append(f"no sources found under {root}")
    errors += header_use_errors(root, nx, allowed)
    return errors


# best-0101: an allowlisted source whose header an NX-built source includes links only if the header itself gives the
# Switch something (inline stubs for non-Apple hosts), or the allow line names the NX file that stubs it
# ("... stubs it"). Otherwise the NRO link fails ~30 min in (companion_blocks / cafe_tls / cafe_vmem, 01-01).
STUB_GUARD = re.compile(r"#if\s+!\s*\(?\s*defined\(__APPLE__\)")


def header_use_errors(root, nx, allowed):
    root = Path(root)
    lines = {}
    for line in (root / ALLOWLIST).read_text().splitlines():
        if line.strip() and not line.startswith("#"):
            path, _, reason = line.strip().partition(" ")
            lines[path] = reason
    nx_text = {}
    for path in nx:
        f = root / path
        if f.suffix in SUFFIXES and f.is_file():
            nx_text[path] = f.read_text(errors="replace")
    header_dirs = [root / "nWiiURuntime/include/runtime", root / "nWiiURuntime/src"]
    errors = []
    for path in sorted(allowed):
        stem = Path(path).stem
        header = next((d / f"{stem}.h" for d in header_dirs if (d / f"{stem}.h").is_file()), None)
        if header is None:
            continue
        inc = re.compile(r'#include\s+"(?:runtime/)?' + re.escape(stem) + r'\.h"')
        users = [p for p, t in nx_text.items() if inc.search(t)]
        # headers included by headers an NX source includes (one level: cafe_coreinit.h -> cafe_tls.h)
        for h in (root / "nWiiURuntime/include/runtime").glob("*.h"):
            if h != header and inc.search(h.read_text(errors="replace")):
                hinc = re.compile(r'#include\s+"(?:runtime/)?' + re.escape(h.stem) + r'\.h"')
                users += [f"{p} (via {h.name})" for p, t in nx_text.items() if hinc.search(t)]
        if not users:
            continue
        reason = lines.get(path, "")
        stubbed = re.search(r"(\S+\.(?:cpp|c|h)) stubs it", reason)
        if STUB_GUARD.search(header.read_text(errors="replace")):
            continue
        if stubbed and any(p.endswith(stubbed.group(1)) for p in nx):
            continue
        errors.append(f"{ALLOWLIST}: {path} is left out, but the NX build uses its header {header.name} "
                      f"({', '.join(sorted(users)[:3])}): add it to {NX_LIST} or give the header Switch stubs")
    return errors


if __name__ == "__main__":
    problems = check(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).resolve().parents[2])
    print("\n".join(problems) if problems else "nx_sources_check: OK")
    sys.exit(1 if problems else 0)
