#pragma once

// nximport (2026-12-24, fablemain items 3 / 5): direct import calls from
// recompiled code and a per-slice cache of the executor's thread-locals.
//
// --direct-imports (generator, needs --pinned-args): a pinned block whose exit
// is a `bl` / `b` / `bc` to an import address tail-calls pin::import_entry
// (pinned_args.cpp) instead of returning to the executor. import_entry flushes
// the pinned registers and the count (exactly flush_exit), then asks the
// executor to run that import in place (Executor::direct_import): the same
// lookup, gate class, handler and action handling as the lean loop
// (NWIIU_LEAN_IMPORT) makes for it, and the same order. Handled and returned
// through lr = it reloads the budget and the pinned registers from the context
// and tail-calls the block at lr (pin::indirect_lean), as the lean loop's next
// iteration would enter it. Every other outcome returns to the executor with
// the context exactly as the lean path leaves it: slice end before the import
// (budget), no handler, a patch at the import, a guest exit / reschedule
// (cpu.import_pending, consumed by the executor right after the block returns)
// or an exception from the handler (rethrown by the executor at the same point
// the lean loop would have let it through). So slice ends, scheduler rounds,
// HLE trace and stops do not move.
//
// The path is armed per native dispatch by run_slice (cpu.import_direct) only
// while the lean loop itself would handle imports: NWIIU_LEAN_IMPORT on, no
// per-dispatch diagnostic, direct pinned entry with the indirect table
// published (NWIIU_NATIVE_CHAIN=2 NWIIU_INDIRECT_CHAIN=1 NWIIU_PINNED_ENTRY=1),
// a module generated with --direct-imports linked (g_direct_imports), and not
// NWIIU_NX_DIRECT_IMPORT=0 (runtime kill switch for A/B on one build).
//
// NWIIU_NX_TLS_CACHE=1 (default off): the executor's per-host-thread state
// used on every import (import cache, call counters, pending action, patch
// bypass, exit counters) lives in one thread-local block; run_slice publishes
// its address in cpu.import_tls once per slice and the lean loop / direct
// import path read it from there instead of one TLS access per use (each one a
// __aarch64_read_tp call on devkitA64).
#include <cstdint>

namespace nwii::runtime {
// Set (static initialiser) by a generated module built with --direct-imports.
extern bool g_direct_imports;
// g_direct_imports and not NWIIU_NX_DIRECT_IMPORT=0 (or the test override).
bool direct_imports_enabled();
// Tests: -1 = follow g_direct_imports + environment, 0 = off, 1 = on.
void set_direct_import_override(int mode);
// Imports run in place by direct_import on the calling host thread (tests, stats).
uint64_t direct_import_calls();
// NWIIU_NX_TLS_CACHE (process-cached; any value but "" / "0" = on).
bool tls_cache_enabled();
// Tests: -1 = follow the environment, 0 = off, 1 = on.
void set_tls_cache_override(int mode);
} // namespace nwii::runtime
