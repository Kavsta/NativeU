#!/usr/bin/env python3
"""Mutation check for the AX mix worker (kirbyengine1): ax.c's worker section and its hand-over in ax_mail, and
dsp.c's collect/busy hooks. Each mutant (one operator or value changed on one line, or a named statement taken
out) is built with test/c/test_ax.c and run with WII_RECOMP_MIX_WORKER=1: the hand-written checks and the made-up
frames' hash (the same as the path without the worker) must both hold, or it is caught (a crash or a hang counts).
Needs clang only.  python3 mutate_mix_worker.py [--limit N] [--jobs 8]"""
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
FLAGS = ["-w", "-O1", "-fno-strict-aliasing", "-fwrapv", "-fsigned-char", "-ffp-contract=off", "-lm"]
SWAPS = [(" == ", " != "), (" != ", " == "), (" && ", " || "), (" || ", " && "), ("!", ""), ("= 1;", "= 0;"),
         ("= 0;", "= 1;"), ("(0)", "(1)"), ("(1)", "(0)"), (" < ", " <= ")]
NAMED = [
    ("    run_list_now();\n    gx_zone_leave(zone);\n    atomic_fetch_add",
     "    atomic_store_explicit(&worker.running, 0, memory_order_release);\n    run_list_now();\n    gx_zone_leave(zone);\n    atomic_fetch_add",
     "completion raised early"),
    ("  mix_collect_now(1);  // The real program", "  // (taken out)", "mail while mixing not waited"),
    ("  mail_state = WAIT_NEXT_TASK;\n}\nstatic void ax_collect", "}\nstatic void ax_collect", "state not moved on"),
    ("      worker.job = 1;\n", "", "job never handed"),
    ("    pthread_join(worker.thread, 0);", "", "stop doesn't join"),
    ("    worker.wanted = 0;  // Later lists", "    // Later lists", "stop leaves lists to a gone worker"),
    ("    worker.stop = 1;\n", "", "stop never asked"),
    ("  if (atomic_load_explicit(&worker.running, memory_order_relaxed)) worker.outputs++;  // Only the worker runs lists then.\n  else dsp_push",
     "  dsp_push", "the worker sends the output's mail itself"),
    ("  for (; worker.outputs; worker.outputs--) dsp_push_mail(DSP_MAIL_SYNC, 1, 0);\n", "", "the output's mail never sent"),
    ("  for (; worker.outputs; worker.outputs--) dsp_push_mail(DSP_MAIL_SYNC, 1, 0);\n  dsp_push_mail(DSP_MAIL_YIELD, 1, LIST_CYCLES);",
     "  dsp_push_mail(DSP_MAIL_YIELD, 1, LIST_CYCLES);\n  for (; worker.outputs; worker.outputs--) dsp_push_mail(DSP_MAIL_SYNC, 1, 0);",
     "the yield ahead of the output's mail"),
    ("  for (; worker.outputs; worker.outputs--) dsp_push_mail(DSP_MAIL_SYNC, 1, 0);\n  mail_state = WAIT_NEXT_TASK;\n}\n\n// The exit",
     "  mail_state = WAIT_NEXT_TASK;\n}\n\n// The exit", "a reset keeps the output's mail for the next start"),
]


def mutants(text):
    a = text.index("enum { WAIT_LIST_SIZE, WAIT_LIST_ADDRESS, WAIT_NEXT_TASK, MIXING };")
    b = text.index("void ax_worker_report")  # ax_worker_stop is inside this range too.
    c = text.index("  case WAIT_LIST_ADDRESS: {")
    d = text.index("    run_list_now();\n    gx_zone_leave(zone);")
    ranges = [(text.count("\n", 0, a) + 1, text.count("\n", 0, b) + 1), (text.count("\n", 0, c) + 1, text.count("\n", 0, d) + 1)]
    lines = text.split("\n")
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if not any(lo <= number <= hi for lo, hi in ranges) or not stripped or stripped.startswith(("//", "#")):
            continue
        for old, new in SWAPS:
            for match in re.finditer(re.escape(old), line):
                changed = line[:match.start()] + new + line[match.end():]
                yield f"{number}: {old.strip()} -> {new.strip()}", "\n".join(lines[:number - 1] + [changed] + lines[number:])


def outcome(text, folder):
    root = Path(folder)
    shutil.copytree(RUNTIME, root / "recomp/runtime", symlinks=True)
    if text is not None:
        (root / "recomp/runtime/ax.c").write_text(text)
    (root / "test/c").mkdir(parents=True)
    shutil.copy(HERE / "harness.h", root / "test/harness.h")
    for name in ("test_ax.c", "test_mix_interrupts.c"):
        shutil.copy(HERE / "c" / name, root / "test/c" / name)
    program = root / "program"
    built = subprocess.run(["clang", str(root / "test/c/test_ax.c"), str(root / "recomp/runtime/dsp_accelerator.c"), *FLAGS,
                            f"-I{root / 'recomp/runtime'}", f"-I{root / 'test'}", "-o", str(program)], capture_output=True, text=True)
    if built.returncode:
        return None
    interrupts = root / "interrupts"  # With the real hardware.c, ios.c and dsp.c: mails and interrupts, in order.
    built = subprocess.run(["clang", str(root / "test/c/test_mix_interrupts.c"),
                            *(str(root / "recomp/runtime" / name) for name in ("ios.c", "dsp.c", "ax.c", "gx_zones.c", "dsp_accelerator.c")),
                            *FLAGS, f"-I{root / 'recomp/runtime'}", f"-I{root / 'test'}", "-o", str(interrupts)], capture_output=True, text=True)
    if built.returncode:
        return None
    for word in ("0", "1"):
        try:
            run = subprocess.run([str(interrupts)], capture_output=True, text=True, timeout=20, env=dict(os.environ, WII_RECOMP_MIX_WORKER=word))
        except subprocess.TimeoutExpired:
            return None
        if run.returncode or not run.stdout.endswith("ok\n"):
            return None
    env = dict(os.environ, WII_RECOMP_MIX_WORKER="1")
    out = []
    for arguments, extra in (([], {}), (["random", "60"], {}), (["random", "60"], {"TEST_AX_STOP_AFTER": "50"}),
                             (["random", "60"], {"TEST_AX_NO_COLLECT": "1"}), (["random", "60"], {"WII_RECOMP_MIX_WORKER": "0"})):
        try:
            run = subprocess.run([str(program), *arguments], capture_output=True, text=True, timeout=60, env=dict(env, **extra))
        except subprocess.TimeoutExpired:
            return None
        if run.returncode or not run.stdout.endswith("ok\n"):
            return None
        out.append(re.search(r"random: .*", run.stdout).group(0) if arguments else "checks")
        if "TEST_AX_STOP_AFTER" in extra:  # ax_worker_stop: the 50th list was the worker's last.
            out.append(re.search(r"worker lists \d+", run.stdout).group(0))
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--limit", type=int, default=0)
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        reference = outcome(None, folder)
    assert reference, "the unchanged code fails"
    source = (RUNTIME / "ax.c").read_text()
    jobs = list(mutants(source))
    for old, new, what in NAMED:
        assert old in source, what
        jobs.append(("named: " + what, source.replace(old, new, 1)))
    if args.limit:
        jobs = jobs[:args.limit]

    def caught(job):
        what, text = job
        with tempfile.TemporaryDirectory() as folder:
            try:
                return what, outcome(text, folder) != reference
            except subprocess.TimeoutExpired:
                return what, True
    survivors = []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for what, dead in pool.map(caught, jobs):
            if not dead:
                survivors.append(what)
    print(f"mix worker mutants: {len(jobs) - len(survivors)}/{len(jobs)} caught")
    for s in survivors:
        print("  survives:", s)


if __name__ == "__main__":
    main()
