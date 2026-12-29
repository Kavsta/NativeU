#!/usr/bin/env python3
"""Runs, in a target tree, every test file of unity_manifest.tsv (host only, synthetic data, no hardware).

  unity_tests.py TREE [--mutants] [--no-cmake] [--only SUBSTRING]
A test file with no runner below is a FAIL, so a new strand test cannot be skipped silently. SKIP is only for a named
missing host library. Result lines: PASS / FAIL / SKIP <file>."""
import argparse
import glob
import os
import shutil
import subprocess
import sys
import tempfile

import unity_manifest
from unity_common import HERE, REPO, git

T, R, RT = "tools/swhdbase/", "runtime/src/", "runtime/tools/"
INC = ["-I" + R + d for d in ("", "yexp", "hle", "gfx/deko", "platform", "yexp/title_pmcs")]
BREW = "/opt/homebrew/"

def nativeu_runtime():
    """NativeU's nWiiURuntime (runtime/lz.h + lz.cpp for check_lz): $UNITY_NATIVEU_RUNTIME, else beside swhd-base"""
    d = os.environ.get("UNITY_NATIVEU_RUNTIME")
    if not d:
        common = git(REPO, "rev-parse", "--path-format=absolute", "--git-common-dir", check=False).strip()
        d = os.path.join(os.path.dirname(os.path.dirname(common)), "NativeU", "nWiiURuntime")
    return d


NATIVEU = nativeu_runtime()

# test .cpp built directly: (standard, extra sources and flags, program arguments)
DIRECT = {
    RT + "yexp_cpak_test.cpp": ("c++17", [R + "hle/yexp_cpak.cpp", "-pthread"], []),
    RT + "yexp_fresh_test.cpp": ("c++20", [], []),
    RT + "yexp_gpu_census_test.cpp": ("c++20", [], []),
    RT + "yexp_guest_io_test.cpp": ("c++20", ["-O2"], []),
    RT + "yexp_keys_test.cpp": ("c++20", [], []),
    RT + "yexp_route_test.cpp": ("c++20", ["-DYEXP_ROUTE_TEST", R + "yexp/yexp_route.cpp"], [R + "yexp/routes/*.txt"]),
    RT + "yexp_shader_census_test.cpp": ("c++20", [], []),
    RT + "yexp_so_diag_test.cpp": ("c++17", [], []),
    RT + "yexp_wua_test.cpp": ("c++20", ["-DYEXP_HAVE_ZSTD=1", "-I" + BREW + "include", R + "hle/yexp_wua.cpp",
                                        R + "hle/yexp_cpak.cpp", BREW + "lib/libzstd.a"], []),
    RT + "vsync_pacing_test.cpp": ("c++20", ["-UNDEBUG"], []),
    T + "test_code_blocks.cpp": ("c++20", [], []),
    T + "test_load_boost.cpp": ("c++20", [], []),
    T + "test_hudload.cpp": ("c++20", [], []),
    T + "test_pmcs_movie_slots.cpp": ("c++20", [], []),
    T + "pmcs-handheld/check_dsp.cpp": ("c++20", [], []),
    T + "pmcs-handheld/check_lz.cpp": ("c++20", ["-I" + NATIVEU + "/include", NATIVEU + "/src/lz.cpp", "-lz"], []),
    T + "pmcs-handheld/check_native.cpp": ("c++20", [], []),
}
NEEDS = {RT + "yexp_wua_test.cpp": BREW + "lib/libzstd.a",
         T + "pmcs-handheld/check_lz.cpp": NATIVEU + "/src/lz.cpp",
         T + "pmcs-handheld/check_movie.cpp": "an FFmpeg host build and a movie file (run by hand)"}
# covered by another runner in the list (which must itself be in the tree)
VIA = {RT + n + ".cpp": T + "test_rdvfast.sh" for n in
       ("rendezvous_test", "yexp_mp_quiet_test", "sampler_targets_test", "mutex_spin_test")}
VIA.update({RT + "yexp_manifest_text_test.cpp": T + "test_manifest_text.sh",
            T + "test_pack_stamp.cpp": T + "test_yexp_pack.sh", T + "test_yexp_pack.py": T + "test_yexp_pack.sh"})
CMAKE = {RT + "yexp_strict_mul_test.cpp": "yexp_strict_mul_test", RT + "yexp_vtx_slots_test.cpp": "yexp_vtx_slots_test",
         "tools/switch/dksh_cache/variant_key_test.cpp": "variant_key_test"}


def is_mutant(p):
    b = os.path.basename(p)
    return b.startswith(("mutate_", "mut_")) or b.endswith("_mutants.sh")


def plan(path, tests):
    """-> ('via', runner) | ('mutant',) | ('py',) | ('sh',) | ('direct',) | ('cmake', target) | ('skip', why) | None"""
    if is_mutant(path):
        return ("mutant",)
    if path in VIA:
        return ("via", VIA[path])
    if path.endswith(".cpp") and path[:-4] + ".sh" in tests:
        return ("via", path[:-4] + ".sh")
    if path.endswith(".py"):
        return ("py",)
    if path.endswith(".sh"):
        return ("sh",)
    if path in CMAKE:
        return ("cmake", CMAKE[path])
    if path in DIRECT:
        return ("direct",)
    if path in NEEDS:
        return ("skip", NEEDS[path])
    return None


DKC = "tools/switch/dksh_cache"


def jobs():
    return os.environ.get("UNITY_JOBS") or str(min(6, os.cpu_count() or 1))


def run(cmd, cwd, timeout=900):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return False, "timeout"
    return p.returncode == 0, (p.stdout + p.stderr).decode("utf-8", "replace")


# a test that cannot run on a host: reported, not a failure. Every other SKIP fails unless --allow-skip names it.
MAY_SKIP = {T + "pmcs-handheld/check_movie.cpp"}


def run_tests(tree, tests, mutants=False, cmake=True, only=""):
    """-> list of (PASS|FAIL|SKIP, path, note)"""
    out, done = [], {}
    tmp = tempfile.mkdtemp(prefix="unity_t.")
    built = {}
    try:
        for path in tests:
            if only not in path:
                continue
            if not os.path.isfile(os.path.join(tree, path)):
                out.append(("FAIL", path, "missing"))
                continue
            how = plan(path, set(tests))
            if how is None:
                out.append(("FAIL", path, "no runner in unity_tests.py"))
                continue
            kind = how[0]
            if kind == "mutant":
                if not mutants:
                    continue
                ok, log = run(["python3", "-B", path] if path.endswith(".py") else ["bash", path], tree, 3600)
            elif kind == "via":
                if not os.path.isfile(os.path.join(tree, how[1])):
                    out.append(("FAIL", path, "its runner %s is missing" % how[1]))
                continue  # the runner reports
            elif kind == "py":
                ok, log = run(["python3", "-B", path], tree)
            elif kind == "sh":
                ok, log = run(["bash", path], tree)
            elif kind == "skip":
                out.append(("SKIP", path, how[1]))
                continue
            elif kind == "direct":
                if path in NEEDS and not os.path.exists(NEEDS[path]):
                    out.append(("SKIP", path, "needs " + NEEDS[path]))
                    continue
                std, extra, argv = DIRECT[path]
                exe = os.path.join(tmp, "t%d" % len(done))
                ok, log = run(["clang++", "-std=" + std, "-O1", "-g", *INC, path, *extra, "-o", exe], tree)
                if ok:
                    args = [f for a in argv for f in sorted(glob.glob(os.path.join(tree, a)))]
                    ok, log = run([exe, *args], tree)
            else:  # cmake: the host build of the shader translator (dksh_cache)
                if not cmake or not shutil.which("cmake"):
                    out.append(("SKIP", path, "cmake build switched off" if not cmake else "needs cmake"))
                    continue
                bdir = os.path.join(tmp, "dkc")
                if "cfg" not in built:
                    built["cfg"] = run(["cmake", "-S", "tools/switch/dksh_cache", "-B", bdir], tree)
                ok, log = built["cfg"]
                if ok:
                    ok, log = run(["cmake", "--build", bdir, "-j", jobs(), "--target", how[1]], tree, 3600)
                if ok:
                    ok, log = run([os.path.join(bdir, how[1])], tree)
            done[path] = ok
            tail = "" if ok else " | ".join(l for l in log.strip().split("\n")[-6:])
            out.append(("PASS" if ok else "FAIL", path, tail))
            print("%s %s %s" % (out[-1][0], path, tail), flush=True)
        # the host shader tool itself: a merge can break it while every test target still builds
        if cmake and not only and os.path.isfile(os.path.join(tree, DKC, "CMakeLists.txt")) and shutil.which("cmake"):
            bdir = os.path.join(tmp, "dkc")
            ok, log = run(["cmake", "-S", DKC, "-B", bdir], tree)
            if ok:
                ok, log = run(["cmake", "--build", bdir, "-j", jobs()], tree, 3600)
            tail = "" if ok else " | ".join(l for l in log.strip().split("\n") if "error" in l)[:600]
            out.append(("PASS" if ok else "FAIL", DKC + " (host build)", tail))
            print("%s %s %s" % out[-1], flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("tree")
    ap.add_argument("--manifest", default=os.path.join(HERE, "unity_manifest.tsv"))
    ap.add_argument("--mutants", action="store_true", help="also run the strands' own mutation scripts (slow)")
    ap.add_argument("--no-cmake", action="store_true")
    ap.add_argument("--only", default="")
    ap.add_argument("--allow-skip", action="append", default=[], metavar="PATH")
    a = ap.parse_args(argv)
    tests = [r[1] for r in unity_manifest.read(a.manifest)[1] if r[0] == "test"]
    res = run_tests(os.path.abspath(a.tree), tests, a.mutants, not a.no_cmake, a.only)
    for r in res:
        if r[0] != "PASS":
            print("%s %s %s" % r)
    n = {k: sum(1 for r in res if r[0] == k) for k in ("PASS", "FAIL", "SKIP")}
    bad = [r[1] for r in res if r[0] == "SKIP" and r[1] not in MAY_SKIP and r[1] not in a.allow_skip]
    print("TESTS: %(PASS)d passed, %(FAIL)d failed, %(SKIP)d skipped" % n)
    if bad:
        print("skipped without leave (--allow-skip): " + " ".join(bad))
    return 1 if n["FAIL"] or bad else 0


if __name__ == "__main__":
    sys.exit(main())
