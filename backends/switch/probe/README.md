# NativeU Switch 1 memory probe

This is a small, standalone homebrew target for comparing two implementations of the same workload on a development machine and on Switch 1. It provides a devkitPro build, a libnx console and timer, an ordered benchmark driver and a synthetic, big-endian memory example. It runs without game files and writes no saves. NativeU's game builder still targets macOS.

## Run on a computer

From the root of the repository, with a C++20 compiler installed, run the following commands.

```sh
cd backends/switch/probe
sh build.sh host
c++ -std=c++20 -O2 -Wall -Wextra -Werror test.cpp -o out/probe-test
./out/probe-test
```

The fixture also forces a failed reset, failed execution and incorrect output on each of ten passes, and checks a stopped clock. Keep assertions enabled.

## Build and run on Switch

Use a devkitPro installation with the Switch development group, devkitA64, libnx, nacptool and elf2nro. With the devkitPro environment loaded, run `sh build.sh` in this directory. Copy only `out/probe.nro` to a new folder such as `sdmc:/switch/nativeu-memory/probe.nro`. Launch the NRO from the Homebrew Menu, record the results and press **+** to exit. The output directory is ignored by Git.

The benchmark warms A and B, then measures **A B B A B A A B**. A checks each access. B checks one containing span. The test restores the same 8 KiB buffer before each pass, runs 262,144 iterations, then checks every byte using a deterministic fingerprint. The expected result is `53b61bdff84d3cd5` on all passes. A successful run prints eight measurements and PASS. A mismatched result, a failed operation or a non-advancing clock fails the test. The intentionally separate, non-inlined range check makes the comparison easy to inspect. These timings do not predict game FPS.

## Adapt the driver to another workload

Use [benchmark.hpp](benchmark.hpp) with your own implementation of the three methods in [synthetic.hpp](synthetic.hpp).

1. In `reset()`, restore a private, deterministic memory and CPU snapshot. Recreate scratch state, signal failures and avoid persistent user saves.
2. In `run(bool grouped)`, execute the same bounded work in both paths. Change only the implementation being measured. Keep original access order, exception state, page protection and watch semantics. Finish pending asynchronous work before returning if you are measuring completion.
3. In `fingerprint()`, include all externally visible outputs. For a real runtime compare registers, faults and changed bytes against a trusted reference outside the timer. Validate images separately. A matching fingerprint alone cannot catch a shared error.
4. Replace the job, labels and synthetic expected value in [main.cpp](main.cpp). Derive a new reference independently on the host. Keep title-specific inputs and generated files outside the repository. Check the same binary on the intended hardware and compare both orders.

This example has a flat, fully writable memory model. A real target needs its own execution engine, validated memory mappings, platform services, rendering, input and audio. The standalone [checked span planner](../../../docs/checked-span-groups.md) illustrates a stricter preflight for real mappings. The sample avoids linking the recompiler and has no game loader.
