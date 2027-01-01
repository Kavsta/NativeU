"""Mutants of the boomblox-abortfix change in gx_fifo.c: each must fail test_fifo_reset.c or the abort scenario."""
import subprocess, sys, os, pathlib
W = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parent.parent  # backends/wii
import shutil, tempfile
OUT = pathlib.Path(sys.argv[2]) if len(sys.argv) > 2 else pathlib.Path(tempfile.mkdtemp())
# Mutants go into a copy of runtime + tests, never the tree (a killed run leaves nothing behind).
COPY = OUT / "wii"
for part in ("recomp/runtime", "test"):
    shutil.copytree(W / part, COPY / part, dirs_exist_ok=True)
W = COPY
SRC = W / "recomp/runtime/gx_fifo.c"
orig = SRC.read_text()
MUTANTS = {
  "single newest cut (old)": ("return passed != added ? atomic_load_explicit(&cut_at[passed % CUTS], memory_order_acquire) : 0;",
                               "return passed != added ? atomic_load_explicit(&cut_at[(added - 1) % CUTS], memory_order_acquire) : 0;"),
  "no wait": ("if (abort_drop_all <= 0 && atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut) {",
              "if (0 && abort_drop_all <= 0 && atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut) {"),
  "default 20 ms": ("long ms = word ? strtol(word, &end, 10) : 2000;", "long ms = word ? strtol(word, &end, 10) : 20;"),
  "duplicates added": ("&& atomic_load_explicit(&cut_at[(added - 1) % CUTS], memory_order_relaxed) >= at) return;",
                       "&& atomic_load_explicit(&cut_at[(added - 1) % CUTS], memory_order_relaxed) >= at + 1000000) return;"),
  "full queue drops new": ("    cuts_merged++;\n    atomic_store_explicit(&cut_at[(added - 1) % CUTS], at, memory_order_release);\n    return;",
                           "    cuts_merged++;\n    return;"),
  "passed never stored": ("if (passed != first) atomic_store_explicit(&cuts_passed, passed, memory_order_release);", ""),
  "strictly before": ("memory_order_acquire) <= parsed) passed++;", "memory_order_acquire) < parsed) passed++;"),
  "drop-all waits": ("if (abort_drop_all <= 0 && atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut) {",
                     "if (atomic_load_explicit(&ring_parsed, memory_order_acquire) < cut) {"),
  "cut added after wait": ("    cut_add(cut);\n    wake_idle();\n    // Dropping", "    wake_idle();\n    // Dropping"),
  "junk word accepted": ("(!word || (end != word && !*end)) && ms >= 0", "ms >= 0"),
  "queue full at 1": ("if (added - passed >= CUTS) {", "if (added - passed >= 1) {"),
}
def run(cmd, env=None):
    e = {k: v for k, v in os.environ.items() if not k.startswith("WII_RECOMP_")}
    e.update(env or {})
    r = subprocess.run(cmd, capture_output=True, text=True, env=e, timeout=120)
    return r.returncode == 0 and r.stdout.endswith("ok\n")
def check():
    flags = ["-w", "-O1", "-fwrapv", f"-I{W/'recomp/runtime'}", f"-I{W/'test'}", "-lm"]
    if subprocess.run(["clang", str(W/"test/c/test_fifo_reset.c"), *flags, "-o", str(OUT/"reset")], capture_output=True).returncode: return "build"
    if subprocess.run(["clang", str(W/"test/c/test_fifo_ring.c"), "-DWII_RECOMP_PIPE_INLINE", *flags, "-o", str(OUT/"ring")], capture_output=True).returncode: return "build"
    if not run([str(OUT/"reset")]): return "reset test"
    for mode in ({}, {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1"}):
        for wait in (None, "0"):
            env = dict(mode, WII_RECOMP_GX_STALL_TEST="300@0t8000")
            if wait: env["WII_RECOMP_ABORT_WAIT_MS"] = wait
            if not run([str(OUT/"ring"), "abort"], env): return f"abort test {mode.get('WII_RECOMP_GX_RING','mapped')} wait={wait}"
    return None
try:
    base = check()
    print("unmutated:", "PASS" if base is None else "FAIL " + base)
    killed = 0
    for name, (a, b) in MUTANTS.items():
        assert orig.count(a) == 1, name
        SRC.write_text(orig.replace(a, b))
        why = check()
        killed += why is not None
        print(f"{'KILLED' if why else 'SURVIVED'}: {name}" + (f" ({why})" if why else ""))
    print(f"{killed}/{len(MUTANTS)} killed")
finally:
    SRC.write_text(orig)
