# Native modules in Wii MEM2

The Wii runtime can bind translated RSO and REL modules in either MEM1 or MEM2.
MEM1 keeps its direct dispatch table. MEM2 allocates dispatch pages on demand, so
an unused 64 MiB bank does not require another full table. Module ownership still
guards every registered function. Unlinking or replacing a module invalidates its
slots before they can run again.

The detector verifies the linked section table, code size and code checksum,
excluding the words the linker relocates. Merely finding executable instructions
in memory does not enable a translation.

Calls between the banks can exceed a PowerPC relative branch's reach. The RSO
linker then supplies an absolute jump stub. Dispatch recognises only the exact
`lis r12; addi r12; mtctr r12; bctr` sequence and its six-instruction form that
stores and restores r12 through `4(r1)`. The native path preserves the stack store,
register changes and LR. It checks the stub after polling interrupts, and does
not cache it, so a loader can safely reuse its memory. Other sequences retain the
existing interpreter fallback.

RSO import calls use the addresses the running linker supplies. The export list
used during translation can predict a different native address when several SDK
variants are present. Such a prediction mismatch is diagnostic; the actual import
must still resolve to native code, directly or through an exact recognised stub.
Fixed REL calls generated to call a specific program function retain strict
expected-target validation.

## Local qualification

The native macOS Black Knight startup previously interpreted a translated module
loaded at `900022e0`. That module also contains SFD movie playback functions. The
new path bound 1,890 functions and eliminated 838 distinct interpreter fallback
destinations on a matched startup route. One before/after sample reduced playback
p95 from 48.25 to 33.61 ms and a module-start stall from 2,966 to 105 ms. These are
runtime frame-submission measurements, not physical Switch results. A repeat
showed variable original-build p95 but recurring intervals over 50 ms; the new
path retained its improvement. Occasional host/display stalls remain separate.

Run the focused verification from `backends/wii/test`:

```sh
python3 -m unittest test_recomp_modules \
  test_recomp_runtime.Runtime.test_modules_loaded_at_run_time \
  test_recomp_runtime.Runtime.test_interpreter \
  test_recomp_runtime.Runtime.test_interpreter_logs_each_address_once
```

The runtime harness covers MEM2 binding through exports and internal entry points,
imports across banks, register and stack effects of both stub forms, unsupported
stub rejection, unload/rebind, owner checks and memory-bank boundaries. Existing
MEM1 binding, changed-code rejection, missing-native-import rejection and fixed
REL target validation remain covered. Generated game code, extracted assets and
private test saves are not part of this documentation or the repository.

## Subsequent hitch attribution

The later presentation-attributed 400 ms event came from synchronous diagnostic timeline export; that work now runs on a writer. The old 51.7 ms sleep coincided with a live CPU sampler, and sampler interference was observed again. These are separate from native module binding. See [native Mac timing](native_hitches.md) and [the game report](../../../docs/games/sonic-black-knight.md) for measured limits and remaining qualification.
