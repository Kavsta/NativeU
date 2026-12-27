#pragma once

// hotcold (2026-12-22): hot/cold layout of recompiled code. docs/hot-layout.md.
//
// NWII_HOT_LAYOUT (build macro, default 0; set for the shard objects by the
// program.cmake of an export generated with `nwiiu-recompile --hot-layout`):
//   - guest memory accessors are one inline arena test; every other case is
//     a call into a cold out-of-line function (memory.h);
//   - the chain guard's patch test is a predicted-not-taken cold call
//     (block_chain.h).
// The compiler then lays the hot path of a block out as one straight run and
// moves the miss code behind it (GCC: into .text.unlikely as <block>.cold).
// Behaviour is identical with the macro on or off.
//
// NWII_HOT_BLOCK marks the blocks named by `nwiiu-recompile --hot-order`
// (blocks a profile saw running).
// GCC/ELF: attribute hot puts the function in .text.hot.<name>, which the
// default linker scripts (devkitA64 switch.ld included) keep together; the
// per-function O2 + reorder-blocks-and-partition moves its miss code into
// .text.unlikely.<name> as <name>.cold (GCC never partitions at -Os, and
// the option alone is off for AArch64). Measured, GCC 16.1, one shard of 128
// blocks: hot text 92.5 -> 84.8 KB, 18.9 KB split off, 75 blocks split.
// Mach-O: no attribute; the export carries hot_order.txt for `ld -order_file`
// (a relink, no recompile).
#ifndef NWII_HOT_LAYOUT
#define NWII_HOT_LAYOUT 0
#endif
#if NWII_HOT_LAYOUT
#define NWII_HL_LIKELY(x) __builtin_expect(!!(x), 1)
#define NWII_HL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define NWII_HL_INLINE __attribute__((always_inline))
#else
#define NWII_HL_LIKELY(x) (x)
#define NWII_HL_UNLIKELY(x) (x)
#define NWII_HL_INLINE
#endif
#define NWII_HL_COLD __attribute__((cold, noinline))
//
// NWII_WARM_BLOCK (nxcode, `--hot-tiers`): profile tier 2 (ran, but outside
// the 99.9 % of block entries). GCC/ELF: attribute hot only, so the block
// joins .text.hot.* behind the packed tiers 0/1 (hot_sections.ld) and keeps
// the build's -Os code (hot alone does not change the code at -Os).
//
// NWII_TIER_ALIAS(name, body) (nxcode, `--hot-tiers`): the block symbol
// `name` for a tier 0/1 body emitted as `body` (nwii_t<tier>_<name>), so its
// hot part is .text.hot.nwii_t<tier>_<name> and the NX link packs each tier
// with one SORT_BY_NAME statement (hot_sections.ld). ELF: an alias (same
// address). Elsewhere: a forwarding entry.
#if defined(__ELF__) && defined(__GNUC__) && !defined(__clang__)
// copy(): the alias takes the body's attributes (no -Wmissing-attributes).
#define NWII_TIER_ALIAS(name, body)                                            \
    extern "C" void name(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&) \
        __attribute__((alias(#body), copy(body)));
#elif defined(__ELF__)
#define NWII_TIER_ALIAS(name, body)                                            \
    extern "C" void name(nwii::runtime::CPUContext&, nwii::runtime::GuestMemory&) \
        __attribute__((alias(#body)));
#else
#define NWII_TIER_ALIAS(name, body)                                            \
    extern "C" void name(nwii::runtime::CPUContext& cpu,                       \
                         nwii::runtime::GuestMemory& memory) {                 \
        body(cpu, memory);                                                     \
    }
#endif
#if defined(__GNUC__) && !defined(__clang__) && defined(__ELF__)
#define NWII_HOT_BLOCK \
    __attribute__((hot, optimize("O2", "reorder-blocks-and-partition")))
#define NWII_WARM_BLOCK __attribute__((hot))
#else
#define NWII_HOT_BLOCK
#define NWII_WARM_BLOCK
#endif
