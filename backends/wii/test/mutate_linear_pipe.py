#!/usr/bin/env python3
"""Mutation check for the linear pipe (kirbyengine1): gx_fifo.c's linear section and cpu.h's window store. Each
mutant (one operator or value changed on one line, or one named statement taken out) is built with
test/c/test_fifo_ring.c and run in the linear modes; its digests must match the old fast path's, or it is caught
(a crash, a hang or a failed check counts as caught). A mutant that still matches is listed as surviving.
Needs clang only. With WII_TEST_PIPE_RECORDING=<.dff> a recorded stream (a few frames) is compared too.
  python3 mutate_linear_pipe.py [--limit N] [--jobs 8]"""
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import tempfile
from pathlib import Path

HERE = Path(__file__).parent
RUNTIME = HERE.parent / "recomp/runtime"
SWAPS = [(" < ", " <= "), (" <= ", " < "), (" > ", " >= "), (" >= ", " > "), (" && ", " || "), (" || ", " && "),
         (" == ", " != "), (" != ", " == "), (" + ", " - "), (" - ", " + "), ("= 1;", "= 0;"), ("++", "--"),
         ("& ~", "& "), ("BURST_BYTES - 1", "BURST_BYTES"), ("RING_BYTES - 1", "RING_BYTES"), ("!", "")]
# Named mutants from the design's proof list: a missing show at a sync point, the room test off by one, no
# register update, no memory fill by either thread, a part burst not moved back.
NAMED = [
    ("gx_fifo.c", "  ring_show();\n  linear_set_registers();", "  linear_set_registers();", "settle without showing"),
    ("gx_fifo.c", "  linear_set_registers();\n  if (!leave) {", "  if (!leave) {", "settle without registers"),
    ("gx_fifo.c", "  linear_mirror_take(shown);  // The commands thread stops", "  // linear_mirror_take(shown);  // The commands thread stops", "leave without filling memory"),
    ("gx_fifo.c", "      linear_mirror_copy(done, written);", "", "commands thread doesn't fill memory"),
    ("gx_fifo.c", "  burst_used = part;", "  burst_used = 0;", "part burst dropped"),
    ("gx_fifo.c", "  if (gx_linear_active) {\n    linear_store(value, bytes);\n    return;\n  }", "", "slow store ignores linear"),
    ("gx_fifo.c", "  gx_linear_settle(1);\n  burst_used = 0;", "  burst_used = 0;", "WPAR without leaving"),
    ("gx_fifo.c", "  if (end > shown + lin.block) end = shown + lin.block;", "", "no block limit"),
    ("gx_fifo.c", "    linear_mirror_take(linear_shown_end());\n", "", "register read without the FIFO's memory"),
    ("gx_fifo.c", "void graphics_update(void) {\n  graphics_show_commands();", "void graphics_update(void) {", "interrupt check shows nothing"),
    ("gx_fifo.c", "  uint64_t shown = gx_linear_active ? linear_shown_end() : ring_head;", "  uint64_t shown = gx_linear_active ? atomic_load_explicit(&ring_written, memory_order_relaxed) : ring_head;", "linear shows nothing at ring_show"),
    ("cpu.h", ">= (uintptr_t)n)", ">= (uintptr_t)n - 1)", "window room off by one"),
    ("cpu.h", "    gx_pipe.lin_at = at + n;", "    gx_pipe.lin_at = at + 4;", "window step fixed"),
]
LINEAR_MODES = [
    {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1"},
    {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1", "WII_RECOMP_PIPE_LINEAR_BLOCK": "64"},
]
REFERENCE_MODE = {"WII_RECOMP_GX_RING": "copy", "WII_RECOMP_PIPE_FAST": "1"}
PIPE_BYTES = str(3 << 20)


def section(text, start, end):
    a = text.index(start)
    return a, text.index(end, a)


def line_mutants(name, text, start, end):
    a, b = section(text, start, end)
    first = text.count("\n", 0, a) + 1
    last = text.count("\n", 0, b) + 1
    lines = text.split("\n")
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if number < first or number > last or not stripped or stripped.startswith(("//", "#", "*")):
            continue
        for old, new in SWAPS:
            for match in re.finditer(re.escape(old), line):
                changed = line[:match.start()] + new + line[match.end():]
                yield name, f"{number}: {old.strip()} -> {new.strip()}", "\n".join(lines[:number - 1] + [changed] + lines[number:])


def environment(extra):
    env = {k: v for k, v in os.environ.items() if not k.startswith("WII_RECOMP_")}
    env.update(extra)
    return env


def build(folder, name, text):
    """A tree like the repository's, the mutated file in place of the real one."""
    root = Path(folder)
    (root / "recomp").mkdir()
    shutil.copytree(RUNTIME, root / "recomp/runtime", symlinks=True)
    if name:
        (root / "recomp/runtime" / name).write_text(text)
    (root / "test/c").mkdir(parents=True)
    for f in ("harness.h",):
        shutil.copy(HERE / f, root / "test" / f)
    for f in ("test_fifo_ring.c", "fifo_stubs.h"):
        shutil.copy(HERE / "c" / f, root / "test/c" / f)
    program = root / "program"
    built = subprocess.run(["clang", str(root / "test/c/test_fifo_ring.c"), "-DWII_RECOMP_PIPE_INLINE",
                            "-DWII_TEST_RING_BYTES=131072", "-w", "-O1", "-fwrapv",
                            f"-I{root / 'recomp/runtime'}", f"-I{root / 'test'}", "-lm", "-o", str(program)],
                           capture_output=True, text=True)
    return program if built.returncode == 0 else None


def digests(program, env):
    """The chip's bytes, the FIFO and the registers; for a linear mode also that it was used and ran on its own
    (entered and left alike, and most stores never left the window: a call only at a window's end)."""
    out = []
    runs = [["pipe", PIPE_BYTES]]
    if os.environ.get("WII_TEST_PIPE_RECORDING"):
        runs.append(["recorded", os.environ["WII_TEST_PIPE_RECORDING"], "6"])
    linear = env.get("WII_RECOMP_PIPE_LINEAR") == "1"
    for arguments in runs:
        result = subprocess.run([str(program), *arguments], capture_output=True, text=True, timeout=60, env=environment(env))
        if result.returncode or not result.stdout.endswith("ok\n"):
            return None
        out.append(re.search(r"(pipe|recorded): .*", result.stdout).group(0))
        # The fast path's burst count is the registers' bookkeeping: linear must count the same bursts.
        bursts = re.search(r"bursts \d+ fast \d+", result.stdout)
        if bursts:
            out.append(bursts.group(0))
        entries, leaves = map(int, re.search(r"linear: entries (\d+) leaves (\d+)", result.stdout).groups())
        if linear and (entries == 0 or entries != leaves):
            return None
        modes = re.search(r"stores (\d+) through hw_write (\d+)", result.stdout)
        if linear and modes and "WII_RECOMP_PIPE_LINEAR_BLOCK" not in env and int(modes.group(2)) * 20 > int(modes.group(1)):
            return None
    return out


# The words: the block size (rounded down to whole bursts, 64 B to 1 MiB, else 4096), and no linear pipe
# without the fast path.
WORD_CASES = [({"WII_RECOMP_PIPE_FAST": "1", "WII_RECOMP_PIPE_LINEAR": "1", "WII_RECOMP_PIPE_LINEAR_BLOCK": block}, want)
              for block, want in (("100", "96"), ("64", "64"), ("1048576", "1048576"), ("1048577", "4096"), ("63", "4096"))]
WORD_CASES.append(({"WII_RECOMP_PIPE_LINEAR": "1"}, None))


def words_ok(program):
    for env, want in WORD_CASES:
        result = subprocess.run([str(program), "pipe", str(1 << 20)], capture_output=True, text=True, timeout=60,
                                env=environment({"WII_RECOMP_GX_RING": "copy", **env}))
        if result.returncode or not result.stdout.endswith("ok\n"):
            return False
        said = re.search(r"linear pipe on \(shown every (\d+) bytes\)", result.stderr)
        entries = int(re.search(r"linear: entries (\d+)", result.stdout).group(1))
        if (said.group(1) if said else None) != want or (entries > 0) != (want is not None):
            return False
    return True


def killed(job, reference):
    name, what, text = job
    with tempfile.TemporaryDirectory() as folder:
        program = build(folder, name, text)
        if not program:
            return name, what, True
        try:
            return name, what, any(digests(program, mode) != reference for mode in LINEAR_MODES) or not words_ok(program)
        except subprocess.TimeoutExpired:
            return name, what, True


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        program = build(folder, None, None)
        reference = digests(program, REFERENCE_MODE)
        assert reference, "the unchanged code fails"
        assert all(digests(program, mode) == reference for mode in LINEAR_MODES), "the unchanged code's linear modes differ"
        assert words_ok(program), "the unchanged code's words fail"
    fifo = (RUNTIME / "gx_fifo.c").read_text()
    cpu = (RUNTIME / "cpu.h").read_text()
    jobs = list(line_mutants("gx_fifo.c", fifo, "// --- The linear pipe", "static void feed_stream"))
    jobs += list(line_mutants("cpu.h", cpu, "  uint8_t *at = gx_pipe.lin_at;", "  if (!gx_pipe.on"))
    for name, old, new, what in NAMED:
        source = fifo if name == "gx_fifo.c" else cpu
        assert old in source, what
        jobs.append((name, "named: " + what, source.replace(old, new, 1)))
    if args.limit:
        jobs = jobs[:args.limit]
    survivors = []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for name, what, dead in pool.map(lambda j: killed(j, reference), jobs):
            if not dead:
                survivors.append(f"{name} {what}")
    print(f"linear pipe mutants: {len(jobs) - len(survivors)}/{len(jobs)} caught")
    for s in survivors:
        print("  survives:", s)


if __name__ == "__main__":
    main()
