# Hot/cold layout of recompiled code

The recompiler emits one host function per guest basic block. A title has hundreds of thousands of
them and the program text is hundreds of MB, laid out in guest address order with the fast path and
every slow path of a block interleaved. A frame runs a few thousand blocks, so the code it touches
is scattered over thousands of pages. Two independent, default-off steps pack it:

| step | switch | what changes | rebuild |
|---|---|---|---|
| cold slow paths | `nwiiu-recompile --hot-layout` / `[generator] hot_layout = true` | `program.cmake` builds the shard objects with `NWII_HOT_LAYOUT=1`; generated sources unchanged | all shards |
| hot-block order | `nwiiu-recompile --hot-order <pcs.txt>` | export gains `hot_order.txt` (Mach-O `ld -order_file`, wired in `program.cmake`) and `hot_order.elf.txt`; listed blocks carry `NWII_HOT_BLOCK` | Mach-O: relink (plus the shards whose marks changed, which compile to the same code); GCC/ELF: marked shards |

Behaviour is identical with either step on or off: the same guest results, faults, instruction
counts and slice ends (tests below).

## Cold slow paths (`NWII_HOT_LAYOUT`, `runtime/hot_layout.h`)

- `GuestMemory::read*/write*` become one inline test of the per-page fast bit (plus the in-page
  offset for multi-byte accesses) followed by the access. Every other case (flat host mapping,
  page cross, traced / partial / unmapped page, fault) is one call into a `cold, noinline`
  `read*_cold` / `write*_cold`, which tries the flat mapping and then the existing `*_slow`
  function. A flat mapping never has fast bits, so testing the bit first cannot change a result.
- `chain_ok_lean` is written as predicted branches; `range_has_patch_slow` is declared cold.
- The compiler then emits the hot path of a block as one straight run from the entry to the chain
  tail and puts all miss code behind it. Before, clang kept a second copy of the code after each
  access for the flat-mapping case and the arena path zigzagged across the whole function.
- GCC splits the cold part of a marked block into `.text.unlikely` (`<block>.cold`); clang on
  Mach-O keeps it at the end of the function (no function splitting on that target).

## Hot-block order

1. Profile. `NWIIU_EXEC_PROFILE=<file> NWIIU_EXEC_PROFILE_BLOCKS=1` makes the executor enter every
   recompiled block itself (no shard dispatcher loop, no chained tails, no lean loop) and count it,
   so the file holds the entry count of every block that ran ("PC COUNT" lines). The run is slow;
   use it only for profiling. Profile every scene that matters and keep the files.
2. Order. `tools/wiiu_hot_order.py order run1.txt run2.txt ... -o hot_pcs.txt` normalises each
   profile, ranks the blocks and writes three tiers (blocks making up 90 % of all block entries,
   up to 99.9 %, every other block that ran), ascending guest address inside a tier so guest
   neighbours stay host neighbours.
3. Generate with `--hot-order hot_pcs.txt`. PCs that are not recompiled block starts are dropped;
   the summary line reports `hot-order=<kept>/<listed>`.
4. Link. On macOS `program.cmake` passes `hot_order.txt` to the linker: listed blocks are placed
   first, in file order, and every other function keeps its place behind them. With GCC the marked
   functions carry `__attribute__((hot))` plus per-function `O2` + `reorder-blocks-and-partition`,
   so they land in `.text.hot.*` (kept together by the default linker scripts) and their miss code
   in `.text.unlikely.*`.
5. Check. `tools/wiiu_hot_order.py size hot_pcs.txt <nm -n output>` reports blocks, bytes, span and
   distinct 16 KiB pages per tier for a linked program.

A profile only moves code. Blocks that never ran in a profile still work exactly as before; they
are just not packed. A stale or partial profile costs speed, never correctness.

## Tests

`memory_hot_layout_test`, `memory_test_hot_layout` (+ gmem modes), `memory_fast_test_hot_layout`,
`chain_gate_hot_layout_test`, `chain_lean_hot_layout_test`, `native_hot_layout_test` (the existing
suites compiled with the macro), `recompile_cli_test` (flags, output files, unchanged bytes when
off), `game_config_test`, `exec_profile_test`, `wiiu_hot_order_test`.

## Switch: layout from console samples (nxlayout, `-DNWIIU_NX_HW_LAYOUT`)

`tools/nx_hw_layout.py build prof.tsv --nm <nm -n -S of the .elf that ran> -o hw_layout.txt` turns
`NWIIU_NX_PROF` samples from the console into heat buckets of input-section names (blocks by
symbol, so samples of one NRO lay out another build of the same export; wait stubs unranked,
veneers dropped). `-DNWIIU_NX_HW_LAYOUT=hw_layout.txt` on the Switch configure makes the link put
the buckets first (hottest first), then the export's tiers, `libnwiiu_runtime.a`, and every other
non-shard input (newlib, libnx, libstdc++, renderer TUs), shards last: the runtime then reaches
libc / libnx / svc stubs by BL instead of long-branch veneers. Link only (export and shard objects
unchanged); empty = the old link. Horizon has no user-mode way to ask for larger code pages, so
fewer 4 KB pages is the lever. Test: `nx_hw_layout_test` (mapping, buckets, order text; with
devkitA64 also a real ld link: hot code front + contiguous + bucket order, negative control on the
old order text, off text links byte-identically).

O2+LTO builds (`-DNWIIU_NX_RUNTIME_OPT=O2lto`, nxpgo): the runtime's functions there carry LTO /
clone names (`f.lto_priv.3`, `f.constprop.0`) that differ from the `-Os` build the samples came
from. `build ... --target-nm <nm -n -S of an earlier build of the same source + flags>` rewrites
each ranked function to every variant of it in that build (exact names, no linker wildcards; `.cold`
parts stay out; blocks keep their names). ltrans units only get per-function sections because the
NRO link line carries `-ffunction-sections` (CMAKE_CXX_FLAGS from the devkitPro toolchain); without
it every LTO function sits in one `.text` per unit and no name can move it (`LtoLink` tests).
