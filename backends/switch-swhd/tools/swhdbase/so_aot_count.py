#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
"""How many compiled-ahead stream-out kernels (YEXP_SO_AOT) a build links.

    so_aot_count.py <nm> <scbl.elf>      -> prints the count (0 = the empty stub)
    so_aot_count.py --nm-output <file>   -> the same from saved `nm -S -C` output (tests)

The generated local/so_aot/so_aot_kernels.cpp holds the table as a static `t` inside yexp_so::aot_table(); each entry
is one yexp_so::AotKernel (0x30 bytes on aarch64 since base/p7 added the whole-program pointer; 0x28 before:
yexp_so_cpu.h static_asserts it). The stub (yexp_so_aot_stub.cpp) has no such object. A size that is
not a multiple of 0x30 is an error (another struct layout: the count would be wrong)."""
import re
import subprocess
import sys

ENTRY = 0x30
SYM = re.compile(r"^[0-9a-fA-F]+ ([0-9a-fA-F]+) [a-zA-Z] yexp_so::aot_table\(unsigned long\*\)::t$")


def count_from_nm(text):
    sizes = [int(m.group(1), 16) for m in (SYM.match(line.strip()) for line in text.splitlines()) if m]
    if not sizes:
        return 0
    if len(sizes) > 1:
        raise ValueError("more than one aot_table()::t: %d" % len(sizes))
    if sizes[0] % ENTRY:
        raise ValueError("aot_table()::t is 0x%x bytes, not a multiple of 0x%x" % (sizes[0], ENTRY))
    return sizes[0] // ENTRY


def main(argv):
    if len(argv) == 2 and argv[0] == "--nm-output":
        with open(argv[1]) as f:
            text = f.read()
    elif len(argv) == 2:
        text = subprocess.run([argv[0], "-S", "-C", argv[1]], check=True, capture_output=True, text=True).stdout
    else:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    try:
        print(count_from_nm(text))
    except ValueError as e:
        print("so_aot_count: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
