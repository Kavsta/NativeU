#pragma once

// nxguest (2026-12-22): forced inlining of the per-guest-instruction helpers
// for GCC builds (devkitA64, the Switch NRO).
//
// The Switch shards are compiled with -Os. GCC's size heuristics then keep
// GuestMemory::read32/write32, chain_ok_lean, ppc::b/bc/cmpi/lfs/stfs/... out
// of line (one COMDAT copy per shard, a `bl` per guest instruction): every
// memory access became a call, every block got a stack frame, and every guest
// register was reloaded from CPUContext after each call. Measured in the
// nxspeed2 NRO: 929 read32, 643 chain_ok_lean and 311 lfs calls in 4 shards.
//
// NWII_HOT_INLINE is 1 only for GCC proper (not clang, so the Mac/clang
// builds keep exactly their current code), unless NWII_NO_HOT_INLINE is
// defined (A/B: -DNWIIU_NX_HOT_INLINE=OFF in platform/switch/CMakeLists.txt).
#if defined(__GNUC__) && !defined(__clang__) && !defined(NWII_NO_HOT_INLINE)
#define NWII_HOT_INLINE 1
// For functions that are already declared inline.
#define NWII_HOT_ATTR [[gnu::always_inline]]
// Data the hot paths read on every block edge: no GOT indirection under -fPIC
// (one adrp + ldr instead of adrp + ldr + ldr). The NRO is one static image.
#define NWII_HOT_DATA __attribute__((visibility("hidden")))
#else
#define NWII_HOT_INLINE 0
#define NWII_HOT_ATTR
#define NWII_HOT_DATA
#endif

// Always-available spellings (both compilers): the split fast/miss memory
// accessors exist in every build so host tests can compare them with the
// legacy accessors; only GCC builds route the normal accessors through them.
#if defined(__GNUC__) || defined(__clang__)
#define NWII_FORCE_INLINE [[gnu::always_inline]] inline
#define NWII_COLD_PATH [[gnu::cold, gnu::noinline]]
#else
#define NWII_FORCE_INLINE inline
#define NWII_COLD_PATH
#endif

// ppc_semantics_inl.h: every helper definition. `inline` everywhere else.
#if NWII_HOT_INLINE
#define NWII_PPC_INLINE [[gnu::always_inline]] inline
#else
#define NWII_PPC_INLINE inline
#endif
